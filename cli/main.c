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

#include <ctype.h>
#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <time.h>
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

#include <madrip-app/madrip-app.h>

enum { EXIT_USAGE = 2, EXIT_INEXACT = 3 };

#if defined(__GNUC__)
#define MADRIP_CLI_PRINTF(f, a) __attribute__((format(printf, f, a)))
#else
#define MADRIP_CLI_PRINTF(f, a)
#endif


#define MAX_FORMATS 8
#define MAX_SETTINGS 32

struct options {
    madrip_ctx *ctx;
    const char *device;
    const char *tracks;
    const char *output;
    const char *formats;
    const char *naming;                 /* -n TEMPLATE */
    const char *album_naming;           /* --album-naming TEMPLATE */
    const char *settings[MAX_SETTINGS]; /* -O FORMAT:NAME=VALUE */
    int setting_count;
    madrip_tags *tags;                  /* -T KEY=VALUE */
    const char *metadata;               /* providers, or "none" */
    const char *provider_settings[MAX_SETTINGS]; /* -M PROVIDER:N=V */
    int provider_setting_count;
    int release;                        /* --release N, 0: pick */
    const char *offset;                 /* --offset N or auto */
    const char *accuraterip_server;     /* NULL: the real one */
    int paranoia;                       /* -1: by the drive */
    int retries;                        /* 0: the default */
    int verbose;
    /* -1 until the command line or the configuration says; then 0 or 1. */
    int accuraterip;
    int replaygain;
    int true_peak;
    int quiet;

    bool metadata_by_default;           /* not chosen: skip unbuilt ones */

    /* The settings: the configuration file under the options. */
    const char *config_path;            /* --config FILE */
    bool no_config;                     /* --no-config */
    madrip_settings *rip_settings;
    char *owned[2];                     /* its device and output, expanded */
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
        "  lookup          look the disc up and show what is found\n"
        "  offset          find the drive's read offset\n"
        "  check-log LOG.. check the checksum that ends madrip's logs\n"
        "  config [ACTION] show or change the configuration file: list\n"
        "                  (the default), path, get KEY, set KEY VALUE,\n"
        "                  add KEY VALUE (another tag), unset KEY; a KEY\n"
        "                  is SECTION.NAME, such as output.format\n"
        "  formats         list the output formats and metadata providers,\n"
        "                  with their options\n"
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
        "  -n, --naming TEMPLATE the files' names, in foobar2000's title\n"
        "                        formatting, '/' between directories\n"
        "                        (default: %s)\n"
        "      --album-naming T  the cue sheet's and log's names, next to\n"
        "                        the first track (default: %%album artist%%\n"
        "                        - %%album%%)\n"
        "  -T, --tag KEY=VALUE   tag every track, such as ARTIST=Someone; it\n"
        "                        overrides what the metadata says\n"
        "  -m, --metadata LIST   where to look the disc up, in order (default:\n"
        "                        musicbrainz,cdtext), or none\n"
        "  -M, --metadata-option P:N=V  set provider P's option N to V, such\n"
        "                        as musicbrainz:server=https://...\n"
        "      --release N       use the Nth release lookup shows (default:\n"
        "                        the first that matches the disc ID)\n"
        "      --offset N|auto   the drive's read offset in samples (default:\n"
        "                        auto, from AccurateRip's list of drives or\n"
        "                        found from the disc; 0 for images)\n"
        "      --[no-]accuraterip  check the rip against AccurateRip (the\n"
        "                        default) or not\n"
        "  -p, --paranoia LEVEL  off, overlap or full (default: full for\n"
        "                        drives, off for images)\n"
        "  -r, --retries N       retries of a bad sector (default: 20)\n"
        "      --[no-]replaygain  measure and tag ReplayGain (the default)\n"
        "                        or not\n"
        "      --peak KIND       true (default) or sample: the ReplayGain\n"
        "                        peak to tag\n"
        "  -q, --quiet           no progress (--no-quiet: progress)\n"
        "  -v, --verbose         more messages; twice for debugging\n"
        "  -h, --help            this help\n"
        "  -V, --version         the version\n"
        "      --config FILE     the configuration file to read, in place\n"
        "                        of the first there of madrip.conf next to\n"
        "                        madrip, yours and the system's (madrip\n"
        "                        config path shows which)\n"
        "      --no-config       read no configuration file\n"
        "\n"
        "Each option but -t, --release and -T has a setting in the\n"
        "configuration file, which the options given override; and its\n"
        "[tags] tag every rip, under -T.  madrip config lists them.\n",
        MADRIP_TEMPLATE_DEFAULT);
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
    if (madrip_drive_open(o->ctx, o->device, drive, &err) != MADRIP_OK) {
        fprintf(stderr, "madrip: %s\n", err.message);
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

static int cmd_drives(const struct options *o)
{
    char **devices;
    madrip_error err;
    if (madrip_list_devices(o->ctx, &devices, &err) != MADRIP_OK) {
        fprintf(stderr, "madrip: %s\n", err.message);
        return EXIT_FAILURE;
    }
    if (!devices[0])
        fprintf(stderr, "madrip: no CD drives found\n");
    for (char **d = devices; *d; d++) {
        madrip_drive *drive;
        madrip_drive_info info;
        printf("%s", *d);
        if (madrip_drive_open(o->ctx, *d, &drive, NULL) == MADRIP_OK) {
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
        printf("%-6s %s%s%s\n", e->name, e->description,
               e->tags ? "" : " (no tags)",
               e->available ? "" : " (not built)");
        const char *line = e->options;
        while (line && *line) {
            const char *end = strchr(line, '\n');
            int n = end ? (int)(end - line) : (int)strlen(line);
            printf("         %.*s\n", n, line);
            line = end ? end + 1 : NULL;
        }
    }
    printf("\nMetadata providers:\n");
    const madrip_provider_info *p;
    for (size_t i = 0; (p = madrip_provider_get(i)); i++) {
        printf("%-12s %s%s%s\n", p->name, p->description,
               p->network ? " (network)" : "",
               p->available ? "" : " (not built)");
        const char *line = p->options;
        while (line && *line) {
            const char *end = strchr(line, '\n');
            int n = end ? (int)(end - line) : (int)strlen(line);
            printf("               %.*s\n", n, line);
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

    madrip_read_options ro;
    madrip_read_options_init(&ro);
    ro.max_retries = o->retries;
    if (madrip_read_pregaps(drive, &toc, &ro, &err) != MADRIP_OK)
        fprintf(stderr, "madrip: %s\n", err.message);

    madrip_drive_info info;
    printf("%s: %s", madrip_drive_is_image(drive) ? "Image" : "Drive",
           madrip_drive_device(drive));
    if (madrip_drive_get_info(drive, &info, NULL) == MADRIP_OK &&
        info.vendor[0])
        printf(" (%s %s %s)", info.vendor, info.model, info.revision);
    printf("\n");
    if (toc.mcn[0])
        printf("MCN: %s\n", toc.mcn);
    madrip_subchannel sub = madrip_drive_subchannel(drive);
    if (!madrip_drive_is_image(drive))
        printf("Q sub-channel: %s\n",
               sub == MADRIP_SUBCHANNEL_RAW ? "raw P-W"
               : sub == MADRIP_SUBCHANNEL_Q ? "formatted Q"
                                            : "not given, so no pregaps");

    printf("\nTrack  Start   Length  Duration  Pregap    Type   Flags     "
           "ISRC\n");
    for (int i = 0; i < toc.track_count; i++) {
        const madrip_track *t = &toc.tracks[i];
        printf("%5d  %6d  %6d  ", t->number, t->start, t->length);
        print_duration(t->length);
        if (t->pregap < 0) {
            printf("  %-8s", "?");
        } else {
            printf("  ");
            print_duration(t->start - t->pregap);
        }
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
/* Metadata                                                              */

/* Split "PREFIX:NAME=VALUE". */
static bool split_setting(const char *s, char *prefix, size_t prefix_size,
                          char *name, size_t name_size, const char **value)
{
    const char *colon = strchr(s, ':'), *eq = strchr(s, '=');
    if (!colon || !eq || eq < colon || colon == s || eq == colon + 1)
        return false;
    size_t pn = (size_t)(colon - s), nn = (size_t)(eq - colon - 1);
    if (pn >= prefix_size || nn >= name_size)
        return false;
    memcpy(prefix, s, pn);
    prefix[pn] = '\0';
    memcpy(name, colon + 1, nn);
    name[nn] = '\0';
    *value = eq + 1;
    return true;
}

#define MAX_PROVIDERS 8

/* Every provider's releases, in the order asked for. */
struct found {
    madrip_releases *lists[MAX_PROVIDERS];
    size_t count;
};

static void found_free(struct found *f)
{
    for (size_t i = 0; i < f->count; i++)
        madrip_releases_free(f->lists[i]);
    f->count = 0;
}

static size_t found_total(const struct found *f)
{
    size_t n = 0;
    for (size_t i = 0; i < f->count; i++)
        n += madrip_releases_count(f->lists[i]);
    return n;
}

/* The @index th release found, from 0. */
static const madrip_release *found_at(const struct found *f, size_t index)
{
    for (size_t i = 0; i < f->count; i++) {
        size_t n = madrip_releases_count(f->lists[i]);
        if (index < n)
            return madrip_releases_at(f->lists[i], index);
        index -= n;
    }
    return NULL;
}

static bool cancel_lookup(void *opaque)
{
    (void)opaque;
    return interrupted != 0;
}

/* Ask each provider in turn.  One that fails is reported and skipped: the
 * rip goes on without its metadata. */
static int lookup_all(const struct options *o, madrip_drive *drive,
                      const madrip_toc *toc, struct found *found)
{
    const char *list = o->metadata ? o->metadata : "musicbrainz,cdtext";
    bool by_default = o->metadata_by_default;
    memset(found, 0, sizeof(*found));
    if (strcmp(list, "none") == 0)
        return EXIT_SUCCESS;

    const char *p = list;
    while (*p) {
        const char *end = strchr(p, ',');
        size_t n = end ? (size_t)(end - p) : strlen(p);
        char name[32];
        if (n == 0 || n >= sizeof(name) || found->count == MAX_PROVIDERS) {
            fprintf(stderr, "madrip: bad metadata list \"%s\"\n", list);
            found_free(found);
            return EXIT_USAGE;
        }
        memcpy(name, p, n);
        name[n] = '\0';
        p = end ? end + 1 : p + n;

        /* By default, the providers this build has; asked for by name, one
         * it lacks is an error. */
        const madrip_provider_info *info = madrip_provider_find(name);
        if (by_default && info && !info->available)
            continue;

        madrip_error err;
        madrip_provider *provider;
        madrip_status pst = madrip_provider_new(o->ctx, name, &provider,
                                                &err);
        if (pst != MADRIP_OK) {
            fprintf(stderr, "madrip: %s%s\n", err.message,
                    pst == MADRIP_ERR_UNSUPPORTED
                        ? ""
                        : " (madrip formats lists them)");
            found_free(found);
            return EXIT_USAGE;
        }
        /* Its options: the configuration's, then -M's. */
        if (madrip_settings_apply_provider(o->rip_settings, provider, &err) !=
            MADRIP_OK) {
            fprintf(stderr, "madrip: %s\n", err.message);
            madrip_provider_free(provider);
            found_free(found);
            return EXIT_USAGE;
        }
        madrip_provider_set_cancel(provider, cancel_lookup, NULL);

        madrip_releases *releases = NULL;
        madrip_status st = madrip_provider_lookup(provider, drive, toc,
                                                  &releases, &err);
        madrip_provider_free(provider);
        if (st == MADRIP_ERR_CANCELLED) {
            found_free(found);
            return 130;
        }
        if (st != MADRIP_OK) {
            fprintf(stderr, "madrip: %s: %s; going on without it\n", name,
                    err.message);
            continue;
        }
        found->lists[found->count++] = releases;
    }
    return EXIT_SUCCESS;
}

/* The release to tag with: --release N, or else the first that matched
 * the disc ID (a close TOC alone is not trusted without asking). */
static const madrip_release *choose_release(const struct options *o,
                                            const struct found *f, int *ret)
{
    size_t total = found_total(f);
    *ret = EXIT_SUCCESS;
    if (o->release > 0) {
        if ((size_t)o->release > total) {
            fprintf(stderr, "madrip: --release %d, but %zu were found\n",
                    o->release, total);
            *ret = EXIT_USAGE;
            return NULL;
        }
        return found_at(f, (size_t)o->release - 1);
    }
    for (size_t i = 0; i < total; i++)
        if (madrip_release_exact(found_at(f, i)))
            return found_at(f, i);
    if (total && !o->quiet)
        fprintf(stderr, "madrip: no release matches the disc ID, only close "
                        "ones: madrip lookup lists them, --release N picks "
                        "one\n");
    return NULL;
}

static void print_tags(const madrip_tags *tags, const char *indent)
{
    const char *k, *v;
    for (size_t i = 0; madrip_tags_at(tags, i, &k, &v); i++)
        printf("%s%s=%s\n", indent, k, v);
}

static int cmd_lookup(const struct options *o)
{
    madrip_drive *drive;
    int ret = open_drive(o, &drive);
    if (ret != EXIT_SUCCESS)
        return ret;
    madrip_error err;
    madrip_toc toc;
    madrip_disc_ids ids;
    if (madrip_read_toc(drive, &toc, &err) != MADRIP_OK ||
        madrip_disc_ids_compute(&toc, &ids, &err) != MADRIP_OK) {
        fprintf(stderr, "madrip: %s\n", err.message);
        madrip_drive_close(drive);
        return EXIT_FAILURE;
    }
    printf("MusicBrainz disc ID: %s\n", ids.musicbrainz);
    printf("freedb disc ID:      %s\n", ids.freedb);
    printf("AccurateRip IDs:     %03d-%08x-%08x-%08x\n", ids.audio_tracks,
           ids.accuraterip_id1, ids.accuraterip_id2, ids.accuraterip_cddb);

    struct found found;
    ret = lookup_all(o, drive, &toc, &found);
    if (ret == EXIT_SUCCESS) {
        size_t total = found_total(&found);
        printf("\n%zu release%s found\n", total, total == 1 ? "" : "s");
        for (size_t i = 0; i < total; i++) {
            const madrip_release *r = found_at(&found, i);
            printf("\n%zu. [%s, %s] %s\n", i + 1, madrip_release_provider(r),
                   madrip_release_exact(r) ? "disc ID" : "close TOC",
                   madrip_release_description(r));
            if (o->verbose) {
                print_tags(madrip_release_album_tags(r), "    ");
                for (int n = 1; n <= MADRIP_MAX_TRACKS; n++) {
                    const madrip_tags *t = madrip_release_track_tags(r, n);
                    if (!t)
                        continue;
                    printf("    track %d:\n", n);
                    print_tags(t, "      ");
                }
            } else {
                for (int n = 1; n <= MADRIP_MAX_TRACKS; n++) {
                    const madrip_tags *t = madrip_release_track_tags(r, n);
                    const char *title = madrip_tags_get(t, "TITLE");
                    const char *artist = madrip_tags_get(t, "ARTIST");
                    if (title)
                        printf("   %2d  %s%s%s\n", n, title,
                               artist ? " / " : "", artist ? artist : "");
                }
            }
        }
    }
    found_free(&found);
    madrip_drive_close(drive);
    return ret;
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
    madrip_read_stats stats;
    madrip_checksums sums;
    madrip_gain gain;
    madrip_ar_result ar;
    bool ar_checked;
};

struct rip {
    const struct options *o;
    madrip_drive *drive;
    madrip_toc toc;
    madrip_output *outputs[MAX_FORMATS];
    char dirs[MAX_FORMATS][4096];
    size_t output_count;
    bool to_stdout;
    madrip_template *naming;
    madrip_replaygain *rg;
    struct found found;
    const madrip_release *release; /* in found, or NULL */
    struct ripped ripped[MADRIP_MAX_TRACKS];
    int ripped_count;
    int first_audio, last_audio, audio_count;
    madrip_accuraterip *ar; /* NULL without AccurateRip */
    int32_t offset;
    char offset_source[96];
    int accurate, checked, silent; /* tracks */
};

/* Does the naming template use %codec% or %format%? */
static bool names_format(const char *naming)
{
    for (const char *p = naming; p && *p; p++) {
        char word[8] = "";
        size_t n = 0;
        if (*p != '%')
            continue;
        while (p[1 + n] && p[1 + n] != '%' && n < sizeof(word) - 1) {
            word[n] = (char)tolower((unsigned char)p[1 + n]);
            n++;
        }
        word[n] = '\0';
        if (p[1 + n] == '%' &&
            (strcmp(word, "codec") == 0 || strcmp(word, "format") == 0))
            return true;
    }
    return false;
}

static int setup_outputs(struct rip *r)
{
    const struct options *o = r->o;
    madrip_error err;
    /* FLAC by default, if this build has it. */
    const madrip_encoder_info *flac = madrip_encoder_find("flac");
    const char *p = o->formats ? o->formats
                    : flac && flac->available ? "flac" : "wav";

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
        madrip_status st = madrip_output_new(name,
                                             &r->outputs[r->output_count],
                                             &err);
        if (st != MADRIP_OK) {
            fprintf(stderr, "madrip: %s%s\n", err.message,
                    st == MADRIP_ERR_UNSUPPORTED
                        ? ""
                        : " (madrip formats lists them)");
            return EXIT_USAGE;
        }
        r->output_count++;
        p = end ? end + 1 : p + n;
    }

    /* -O names a format written (the settings have its option already). */
    for (int i = 0; i < o->setting_count; i++) {
        const char *s = o->settings[i];
        size_t fn = strcspn(s, ":");
        bool written = false;
        for (size_t k = 0; k < r->output_count && !written; k++) {
            const char *name = madrip_output_encoder(r->outputs[k])->name;
            written = strlen(name) == fn && strncmp(name, s, fn) == 0;
        }
        if (!written) {
            fprintf(stderr, "madrip: -O %s: %.*s is not among the formats "
                            "written\n", s, (int)fn, s);
            return EXIT_USAGE;
        }
    }
    /* Each format's options: the configuration's, then -O's. */
    for (size_t k = 0; k < r->output_count; k++) {
        if (madrip_settings_apply_output(o->rip_settings, r->outputs[k], &err) !=
            MADRIP_OK) {
            fprintf(stderr, "madrip: %s\n", err.message);
            return EXIT_USAGE;
        }
    }

    if (madrip_template_parse(o->naming ? o->naming : MADRIP_TEMPLATE_DEFAULT,
                              &r->naming, &err) != MADRIP_OK) {
        fprintf(stderr, "madrip: %s\n", err.message);
        return EXIT_USAGE;
    }

    r->to_stdout = o->output && strcmp(o->output, "-") == 0;
    if (r->to_stdout && r->output_count > 1) {
        fprintf(stderr, "madrip: standard output takes one format\n");
        return EXIT_USAGE;
    }

    /* One directory, or one per format, unless the names already tell
     * the formats apart. */
    const char *base = o->output && !r->to_stdout ? o->output : ".";
    bool named_by_format = names_format(o->naming);
    for (size_t i = 0; i < r->output_count && !r->to_stdout; i++) {
        const char *name = madrip_output_encoder(r->outputs[i])->name;
        if (r->output_count == 1 || named_by_format)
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
    /* The MCN is the release's UPC/EAN barcode. */
    if (ok && r->toc.mcn[0])
        ok = madrip_tags_set(tags, "BARCODE", r->toc.mcn);
    /* The release's metadata over what the disc says... */
    if (ok && r->release) {
        ok = madrip_tags_merge(tags, madrip_release_album_tags(r->release));
        const madrip_tags *track = madrip_release_track_tags(r->release,
                                                             t->number);
        if (ok && track)
            ok = madrip_tags_merge(tags, track);
    }
    /* ...except the ISRC, which the disc gives for this very pressing... */
    if (ok && t->isrc[0])
        ok = madrip_tags_set(tags, "ISRC", t->isrc);
    /* ...then the configuration's tags, and -T over everything. */
    const madrip_tags *every = madrip_settings_tags(r->o->rip_settings);
    if (ok && every)
        ok = madrip_tags_merge(tags, every);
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

/* --------------------------------------------------------------------- */
/* AccurateRip and the read offset                                        */

/* Track @n's number as AccurateRip counts: audio tracks only, from 1. */
static int ar_number(const madrip_toc *toc, int n)
{
    int count = 0;
    for (int i = 0; i < toc->track_count && toc->tracks[i].number <= n; i++)
        count += toc->tracks[i].audio;
    return count;
}

/* The disc's AccurateRip entries, or NULL if it cannot be asked (then
 * the rip goes on unchecked). */
static madrip_accuraterip *fetch_accuraterip(const struct options *o,
                                             const madrip_toc *toc)
{
    if (!o->accuraterip)
        return NULL;
    madrip_error err;
    madrip_accuraterip *db = NULL;
    if (madrip_accuraterip_fetch(o->ctx, toc, o->accuraterip_server,
                                 cancel_lookup,
                                 NULL, &db, &err) != MADRIP_OK) {
        fprintf(stderr, "madrip: %s; the rip cannot be checked\n",
                err.message);
        return NULL;
    }
    if (!madrip_accuraterip_pressings(db) && !o->quiet)
        fprintf(stderr, "madrip: AccurateRip does not know this disc yet\n");
    return db;
}

static void print_candidates(const madrip_offset_candidate *c, size_t n,
                             FILE *f)
{
    for (size_t i = 0; i < n; i++)
        fprintf(f, "  %+5d samples: %d track%s, confidence %u\n",
                c[i].offset, c[i].tracks, c[i].tracks == 1 ? "" : "s",
                c[i].confidence);
}

/* The read offset to use: --offset N; for images 0; otherwise the
 * drive's in AccurateRip's list, or found from this disc, or 0. */
static int resolve_offset(const struct options *o, madrip_drive *drive,
                          const madrip_toc *toc,
                          const madrip_accuraterip *db, int32_t *offset,
                          char *source, size_t source_size)
{
    *offset = 0;
    snprintf(source, source_size, "unknown, so 0: AccurateRip cannot "
                                  "match");
    if (o->offset && strcmp(o->offset, "auto") != 0) {
        char *end;
        long n = strtol(o->offset, &end, 10);
        if (!*o->offset || *end || n < -MADRIP_MAX_OFFSET ||
            n > MADRIP_MAX_OFFSET) {
            fprintf(stderr, "madrip: --offset takes auto or -%d to %d, not "
                            "\"%s\"\n", MADRIP_MAX_OFFSET, MADRIP_MAX_OFFSET,
                    o->offset);
            return EXIT_USAGE;
        }
        *offset = (int32_t)n;
        snprintf(source, source_size, "given with --offset");
        return EXIT_SUCCESS;
    }
    if (madrip_drive_is_image(drive)) {
        snprintf(source, source_size, "a disc image needs none");
        return EXIT_SUCCESS;
    }

    madrip_error err;
    madrip_drive_info info;
    bool found = false;
    uint32_t submissions = 0;
    if (madrip_drive_get_info(drive, &info, &err) == MADRIP_OK &&
        madrip_drive_offset_lookup(o->ctx, &info, o->accuraterip_server,
                                   cancel_lookup, NULL, &found, offset,
                                   &submissions, &err) != MADRIP_OK)
        fprintf(stderr, "madrip: %s\n", err.message);
    if (found) {
        snprintf(source, source_size, "AccurateRip's list of drives, %u "
                                      "submissions", submissions);
        if (!o->quiet)
            fprintf(stderr, "Read offset: %+d samples (AccurateRip's list, "
                            "%u submissions)\n", *offset, submissions);
        return EXIT_SUCCESS;
    }

    if (db && madrip_accuraterip_pressings(db)) {
        madrip_offset_candidate c[4];
        size_t n = 0;
        madrip_read_options ro;
        madrip_read_options_init(&ro);
        ro.paranoia = o->paranoia;
        ro.max_retries = o->retries;
        if (madrip_offset_detect(drive, toc, db, &ro, c, 4, &n, &err) !=
            MADRIP_OK) {
            fprintf(stderr, "madrip: %s\n", err.message);
        } else if (n && c[0].tracks >= 2) {
            *offset = c[0].offset;
            snprintf(source, source_size, "found from this disc: %d tracks "
                                          "agree", c[0].tracks);
            if (!o->quiet)
                fprintf(stderr, "Read offset: %+d samples (found from this "
                                "disc: %d tracks agree)\n", *offset,
                        c[0].tracks);
            if (n > 1 && c[1].tracks == c[0].tracks) {
                fprintf(stderr, "madrip: other pressings give other offsets "
                                "too:\n");
                print_candidates(c + 1, n - 1, stderr);
                fprintf(stderr, "madrip: a second disc tells them apart "
                                "(madrip offset); --offset sets it\n");
            }
            return EXIT_SUCCESS;
        }
    }
    fprintf(stderr, "madrip: the drive's read offset is unknown, so the rip "
                    "uses 0 and AccurateRip will not match: give it with "
                    "--offset, or rip a disc AccurateRip knows to find it "
                    "(madrip offset)\n");
    return EXIT_SUCCESS;
}

static int cmd_offset(const struct options *o)
{
    madrip_drive *drive;
    int ret = open_drive(o, &drive);
    if (ret != EXIT_SUCCESS)
        return ret;
    madrip_error err;
    madrip_drive_info info;
    madrip_toc toc;
    if (madrip_drive_get_info(drive, &info, &err) == MADRIP_OK &&
        info.vendor[0]) {
        bool found = false;
        int32_t offset = 0;
        uint32_t submissions = 0;
        printf("Drive: %s %s %s\n", info.vendor, info.model, info.revision);
        if (madrip_drive_offset_lookup(o->ctx, &info, o->accuraterip_server,
                                       cancel_lookup, NULL, &found, &offset,
                                       &submissions, &err) != MADRIP_OK)
            fprintf(stderr, "madrip: %s\n", err.message);
        else if (found)
            printf("AccurateRip's list: %+d samples (%u submissions)\n",
                   offset, submissions);
        else
            printf("AccurateRip's list: not listed\n");
    }

    if (madrip_read_toc(drive, &toc, &err) != MADRIP_OK) {
        printf("No disc to find the offset from: %s\n", err.message);
        madrip_drive_close(drive);
        return EXIT_SUCCESS;
    }
    madrip_accuraterip *db = NULL;
    if (madrip_accuraterip_fetch(o->ctx, &toc, o->accuraterip_server,
                                 cancel_lookup,
                                 NULL, &db, &err) != MADRIP_OK) {
        fprintf(stderr, "madrip: %s\n", err.message);
        ret = EXIT_FAILURE;
    } else if (!madrip_accuraterip_pressings(db)) {
        printf("AccurateRip does not know this disc: try another\n");
    } else {
        madrip_offset_candidate c[8];
        size_t n = 0;
        madrip_read_options ro;
        madrip_read_options_init(&ro);
        ro.paranoia = o->paranoia;
        ro.max_retries = o->retries;
        if (madrip_offset_detect(drive, &toc, db, &ro, c, 8, &n, &err) !=
            MADRIP_OK) {
            fprintf(stderr, "madrip: %s\n", err.message);
            ret = EXIT_FAILURE;
        } else if (!n) {
            printf("From this disc: no offset within %d samples matches\n",
                   MADRIP_MAX_OFFSET);
        } else {
            printf("From this disc (%zu pressings in AccurateRip):\n",
                   madrip_accuraterip_pressings(db));
            print_candidates(c, n, stdout);
            if (n > 1)
                printf("Other pressings put the audio elsewhere on their "
                       "discs, so one disc\ncannot tell them from the "
                       "drive's offset: the likeliest comes first, and\n"
                       "another disc confirms it.\n");
        }
    }
    madrip_accuraterip_free(db);
    madrip_drive_close(drive);
    return ret;
}

/* --------------------------------------------------------------------- */
/* The cue sheet and the log                                              */

typedef struct text {
    char *s;
    size_t len, cap;
    bool failed;
} text;

static void textf(text *t, const char *fmt, ...) MADRIP_CLI_PRINTF(2, 3);

static void textf(text *t, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0 || t->failed) {
        t->failed = true;
        return;
    }
    if (t->len + (size_t)n + 1 > t->cap) {
        size_t cap = t->cap ? t->cap : 4096;
        while (cap < t->len + (size_t)n + 1)
            cap *= 2;
        char *s = realloc(t->s, cap);
        if (!s) {
            t->failed = true;
            return;
        }
        t->s = s;
        t->cap = cap;
    }
    va_start(ap, fmt);
    vsnprintf(t->s + t->len, (size_t)n + 1, fmt, ap);
    va_end(ap);
    t->len += (size_t)n;
}

static void text_duration(text *t, int32_t sectors)
{
    int32_t s = sectors / MADRIP_SECTORS_PER_SECOND;
    textf(t, "%02d:%02d.%02d", s / 60, s % 60,
          sectors % MADRIP_SECTORS_PER_SECOND);
}

static const char *paranoia_name(int level, bool image)
{
    if (level < 0)
        level = image ? MADRIP_PARANOIA_OFF : MADRIP_PARANOIA_FULL;
    return level == MADRIP_PARANOIA_OFF       ? "off"
           : level == MADRIP_PARANOIA_OVERLAP ? "overlap"
                                              : "full";
}

/* "; 40 of digital silence, ...", for the AccurateRip summary. */
static const char *silence_note(int silent)
{
    static char note[96];
    if (!silent)
        return "";
    snprintf(note, sizeof(note), "; %d of digital silence, which "
                                 "AccurateRip does not check", silent);
    return note;
}

/* The log: what was done, in order, and what came of it. */
static void build_log(const struct rip *r, const madrip_gain *album,
                      bool album_gain, text *t)
{
    const struct options *o = r->o;
    char when[64] = "";
    time_t now = time(NULL);
    const struct tm *utc = gmtime(&now);
    if (utc)
        strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S UTC", utc);
    textf(t, "madrip %s, rip log, %s\n\n", madrip_version(), when);

    madrip_drive_info info;
    madrip_error err;
    bool image = madrip_drive_is_image(r->drive);
    textf(t, "%-16s%s", image ? "Image:" : "Drive:",
          madrip_drive_device(r->drive));
    if (madrip_drive_get_info(r->drive, &info, &err) == MADRIP_OK &&
        info.vendor[0])
        textf(t, " (%s %s %s)", info.vendor, info.model, info.revision);
    textf(t, "\n%-16s%+d samples (%s)\n", "Read offset:", r->offset,
          r->offset_source);
    textf(t, "%-16s%s", "Paranoia:", paranoia_name(o->paranoia, image));
    if (strcmp(paranoia_name(o->paranoia, image), "off") != 0)
        textf(t, ", %d retries", o->retries > 0 ? o->retries : 20);
    madrip_subchannel sub = madrip_drive_subchannel(r->drive);
    textf(t, "\n%-16s%s\n", "Pregaps:",
          image                         ? "from the image"
          : sub == MADRIP_SUBCHANNEL_RAW ? "Q sub-channel, raw P-W"
          : sub == MADRIP_SUBCHANNEL_Q   ? "Q sub-channel, formatted"
                                         : "unknown (no Q sub-channel)");

    madrip_disc_ids ids;
    if (madrip_disc_ids_compute(&r->toc, &ids, &err) == MADRIP_OK) {
        textf(t, "%-16s%s\n", "MusicBrainz ID:", ids.musicbrainz);
        textf(t, "%-16s%s\n", "freedb ID:", ids.freedb);
        textf(t, "%-16s%03d-%08x-%08x-%08x\n", "AccurateRip ID:",
              ids.audio_tracks, ids.accuraterip_id1, ids.accuraterip_id2,
              ids.accuraterip_cddb);
    }
    if (r->toc.mcn[0])
        textf(t, "%-16s%s\n", "MCN:", r->toc.mcn);
    if (r->release)
        textf(t, "%-16s%s [%s, %s]\n", "Release:",
              madrip_release_description(r->release),
              madrip_release_provider(r->release),
              madrip_release_exact(r->release) ? "by disc ID" : "picked");
    else
        textf(t, "%-16s%s\n", "Release:", "none");
    textf(t, "%-16s", "Formats:");
    for (size_t i = 0; i < r->output_count; i++)
        textf(t, "%s%s", i ? ", " : "",
              madrip_output_encoder(r->outputs[i])->name);
    for (int i = 0; i < o->setting_count; i++)
        textf(t, "%s%s", i ? ", " : " (", o->settings[i]);
    textf(t, "%s\n", o->setting_count ? ")" : "");
    textf(t, "%-16s%s\n", "ReplayGain:",
          !o->replaygain ? "off"
          : o->true_peak ? "2.0 (EBU R 128, -18 LUFS), true peak"
                         : "2.0 (EBU R 128, -18 LUFS), sample peak");
    textf(t, "%-16s%s\n", "AccurateRip:",
          !o->accuraterip ? "off"
          : !r->ar        ? "could not be asked"
          : madrip_accuraterip_pressings(r->ar)
              ? "the disc is in the database"
              : "the disc is not in the database");

    textf(t, "\nTrack   Start  Length  Duration  Pregap    Type   ISRC\n");
    for (int i = 0; i < r->toc.track_count; i++) {
        const madrip_track *k = &r->toc.tracks[i];
        textf(t, "%5d  %6d  %6d  ", k->number, k->start, k->length);
        text_duration(t, k->length);
        textf(t, "  ");
        if (k->pregap < 0)
            textf(t, "%-8s", "?");
        else
            text_duration(t, k->start - k->pregap);
        textf(t, "  %-5s  %s\n", k->audio ? "audio" : "data", k->isrc);
    }
    textf(t, "Lead-out %6d\n", r->toc.leadout);

    int exact = 0;
    for (int i = 0; i < r->ripped_count; i++) {
        const struct ripped *d = &r->ripped[i];
        textf(t, "\nTrack %02d\n", d->number);
        for (size_t k = 0; k < r->output_count; k++)
            textf(t, "  File:         %s\n", d->paths[k]);
        textf(t, "  Read:         %d sectors, %u read errors, %u fixups, "
                 "%u drift, %u skipped\n",
              d->stats.sectors, d->stats.read_errors, d->stats.fixups,
              d->stats.drift, d->stats.skips);
        exact += d->stats.skips == 0;
        textf(t, "  CRC32:        %08X\n", d->sums.crc32);
        textf(t, "  AccurateRip:  v1 %08X, v2 %08X", d->sums.accuraterip_v1,
              d->sums.accuraterip_v2);
        if (!d->ar_checked)
            textf(t, "\n");
        else if (d->ar.accurate)
            textf(t, ": accurate, confidence %u (v2) + %u (v1) of %u\n",
                  d->ar.confidence_v2, d->ar.confidence_v1, d->ar.total);
        else if (d->ar.silent)
            textf(t, ": digital silence, which it does not check\n");
        else if (d->ar.in_database)
            textf(t, ": no match among %u rips\n", d->ar.total);
        else
            textf(t, ": not in the database\n");
        if (o->replaygain && d->gain.valid)
            textf(t, "  ReplayGain:   %+.2f dB, peak %.6f, true peak %.6f, "
                     "%.2f LUFS\n",
                  d->gain.gain, d->gain.peak, d->gain.true_peak,
                  d->gain.loudness);
        else if (o->replaygain)
            textf(t, "  ReplayGain:   silence\n");
    }

    textf(t, "\n");
    if (album_gain && album->valid)
        textf(t, "Album ReplayGain: %+.2f dB, peak %.6f, true peak %.6f, "
                 "%.2f LUFS\n",
              album->gain, album->peak, album->true_peak, album->loudness);
    if (r->checked || r->silent)
        textf(t, "AccurateRip:  %d of %d tracks accurate%s\n", r->accurate,
              r->checked, silence_note(r->silent));
    textf(t, "Result:       %d of %d tracks read exactly%s\n", exact,
          r->ripped_count,
          exact == r->ripped_count ? "" : "; the others had sectors skipped");
}

/* @file's path relative to @dir, both with '/'. */
static char *relative_to(const char *dir, const char *file)
{
    size_t dl = strlen(dir);
    if (strncmp(file, dir, dl) == 0 && file[dl] == '/') {
        char *rel = malloc(strlen(file + dl + 1) + 1);
        if (rel)
            strcpy(rel, file + dl + 1);
        return rel;
    }
    /* Elsewhere: up from @dir to the directories they share, then down. */
    size_t common = 0;
    for (size_t i = 0; dir[i] && dir[i] == file[i]; i++)
        if (dir[i] == '/')
            common = i + 1;
    const char *rest = dir + common;
    size_t ups = *rest ? 1 : 0;
    for (const char *c = rest; *c; c++)
        ups += *c == '/';
    char *rel = malloc(ups * 3 + strlen(file + common) + 1);
    if (!rel)
        return NULL;
    rel[0] = '\0';
    for (size_t k = 0; k < ups; k++)
        strcat(rel, "../");
    strcat(rel, file + common);
    return rel;
}

static char *dir_of(const char *path)
{
    const char *slash = strrchr(path, '/');
    size_t n = slash ? (size_t)(slash - path) : 1;
    char *d = malloc(n + 1);
    if (d) {
        memcpy(d, slash ? path : ".", n);
        d[n] = '\0';
    }
    return d;
}

/* Write the log, and (for a whole disc) the cue sheet, next to each
 * format's first track. */
static int write_reports(struct rip *r, const madrip_gain *album,
                         bool album_gain, bool whole)
{
    const struct options *o = r->o;
    if (r->to_stdout || !r->ripped_count)
        return EXIT_SUCCESS;
    madrip_error err;
    madrip_template *naming = NULL;
    if (madrip_template_parse(o->album_naming ? o->album_naming
                                              : MADRIP_TEMPLATE_ALBUM_DEFAULT,
                              &naming, &err) != MADRIP_OK) {
        fprintf(stderr, "madrip: %s\n", err.message);
        return EXIT_USAGE;
    }
    char *name = NULL;
    if (madrip_template_path(naming, r->ripped[0].tags, &name, &err) !=
        MADRIP_OK) {
        madrip_template_free(naming);
        fprintf(stderr, "madrip: %s\n", err.message);
        return EXIT_FAILURE;
    }
    madrip_template_free(naming);

    text log = {0};
    build_log(r, album, album_gain, &log);
    char sum[MADRIP_LOG_CHECKSUM_SIZE];
    if (log.failed ||
        madrip_log_checksum(log.s, log.len, sum, &err) != MADRIP_OK) {
        free(name);
        free(log.s);
        fprintf(stderr, "madrip: out of memory\n");
        return EXIT_FAILURE;
    }

    int ret = EXIT_SUCCESS;
    char comment[64];
    snprintf(comment, sizeof(comment), "madrip %s", madrip_version());
    for (size_t k = 0; k < r->output_count && ret == EXIT_SUCCESS; k++) {
        char *dir = dir_of(r->ripped[0].paths[k]);
        size_t n = dir ? strlen(dir) + strlen(name) + 8 : 0;
        char *path = dir ? malloc(n) : NULL;
        if (!path) {
            free(dir);
            ret = EXIT_FAILURE;
            break;
        }

        snprintf(path, n, "%s/%s.log", dir, name);
        FILE *f = madrip_make_parent_dirs(path, &err) == MADRIP_OK
                      ? fopen(path, "wb")
                      : NULL;
        if (!f || fwrite(log.s, 1, log.len, f) != log.len ||
            fprintf(f, "%s\n", sum) < 0) {
            fprintf(stderr, "madrip: %s: cannot write\n", path);
            ret = EXIT_FAILURE;
        }
        if (f && fclose(f) != 0) {
            fprintf(stderr, "madrip: %s: cannot write\n", path);
            ret = EXIT_FAILURE;
        }

        if (ret == EXIT_SUCCESS && whole) {
            madrip_cue_file files[MADRIP_MAX_TRACKS];
            char *rel[MADRIP_MAX_TRACKS] = {NULL};
            int count = 0;
            for (int i = 0; i < r->ripped_count; i++) {
                rel[i] = relative_to(dir, r->ripped[i].paths[k]);
                files[i].number = r->ripped[i].number;
                files[i].path = rel[i];
                files[i].tags = r->ripped[i].tags;
                count += rel[i] != NULL;
            }
            snprintf(path, n, "%s/%s.cue", dir, name);
            if (count != r->ripped_count ||
                madrip_cue_write(path, &r->toc, r->ripped[0].tags, files,
                                 (size_t)count, comment, &err) != MADRIP_OK) {
                fprintf(stderr, "madrip: %s\n",
                        count != r->ripped_count ? "out of memory"
                                                 : err.message);
                ret = EXIT_FAILURE;
            }
            for (int i = 0; i < r->ripped_count; i++)
                free(rel[i]);
        }
        free(path);
        free(dir);
    }
    if (!whole && !o->quiet)
        fprintf(stderr, "madrip: only some tracks were ripped, so there is "
                        "no cue sheet\n");
    free(name);
    free(log.s);
    return ret;
}

static int cmd_check_log(int argc, char **argv, int first)
{
    if (first >= argc) {
        fprintf(stderr, "madrip: check-log takes the logs to check\n");
        return EXIT_USAGE;
    }
    int ret = EXIT_SUCCESS;
    for (int i = first; i < argc; i++) {
        FILE *f = fopen(argv[i], "rb");
        char *data = NULL;
        size_t size = 0, cap = 0, n;
        char buf[65536];
        while (f && (n = fread(buf, 1, sizeof(buf), f)) > 0) {
            if (size + n > cap) {
                cap = (size + n) * 2;
                char *d = realloc(data, cap);
                if (!d)
                    break;
                data = d;
            }
            memcpy(data + size, buf, n);
            size += n;
        }
        if (!f) {
            fprintf(stderr, "madrip: %s: %s\n", argv[i], strerror(errno));
            ret = EXIT_FAILURE;
            continue;
        }
        fclose(f);
        madrip_log_check result;
        madrip_error err;
        if (madrip_log_verify(data, size, &result, &err) != MADRIP_OK) {
            fprintf(stderr, "madrip: %s: %s\n", argv[i], err.message);
            ret = EXIT_FAILURE;
        } else if (result == MADRIP_LOG_CHECK_OK) {
            printf("%s: checksum matches\n", argv[i]);
        } else {
            printf("%s: %s\n", argv[i],
                   result == MADRIP_LOG_CHECK_CHANGED
                       ? "CHANGED: the checksum does not match"
                       : "no madrip checksum");
            ret = EXIT_INEXACT;
        }
        free(data);
    }
    return ret;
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
        if (!r->to_stdout) {
            /* For the name only: %codec% (foobar2000's) and %format%
             * (cyanrip's), "FLAC" or "MP3". */
            char codec[16];
            const char *e = madrip_output_encoder(r->outputs[i])->name;
            size_t k = 0;
            for (; e[k] && k < sizeof(codec) - 1; k++)
                codec[k] = (char)toupper((unsigned char)e[k]);
            codec[k] = '\0';
            madrip_tags *naming_tags = madrip_tags_copy(done->tags);
            char *name = NULL;
            if (!naming_tags || !madrip_tags_set(naming_tags, "CODEC", codec) ||
                !madrip_tags_set(naming_tags, "FORMAT", codec)) {
                madrip_tags_free(naming_tags);
                fprintf(stderr, "madrip: out of memory\n");
                return EXIT_FAILURE;
            }
            madrip_status nst = madrip_template_path(r->naming, naming_tags,
                                                     &name, &err);
            madrip_tags_free(naming_tags);
            if (nst != MADRIP_OK) {
                fprintf(stderr, "madrip: %s\n", err.message);
                return EXIT_FAILURE;
            }
            snprintf(path, sizeof(path), "%s/%s.%s", r->dirs[i], name,
                     madrip_output_encoder(r->outputs[i])->extension);
            free(name);
            if (madrip_make_parent_dirs(path, &err) != MADRIP_OK) {
                fprintf(stderr, "madrip: %s\n", err.message);
                return EXIT_FAILURE;
            }
        }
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
    ro.offset = r->offset;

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
    done->stats = stats;
    done->sums = sums;
    done->gain = gain;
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
    if (r->ar && madrip_accuraterip_pressings(r->ar)) {
        madrip_ar_result ar;
        madrip_accuraterip_verify(r->ar, ar_number(&r->toc, n), &sums, &ar);
        done->ar = ar;
        done->ar_checked = true;
        if (ar.silent && !ar.accurate) {
            r->silent++;
        } else {
            r->checked++;
            r->accurate += ar.accurate;
        }
        if (!o->quiet) {
            if (ar.accurate)
                fprintf(stderr, "          AccurateRip: accurate, "
                                "confidence %u (v2) + %u (v1) of %u\n",
                        ar.confidence_v2, ar.confidence_v1, ar.total);
            else if (ar.silent)
                fprintf(stderr, "          AccurateRip: digital silence, "
                                "which it does not check\n");
            else if (ar.in_database)
                fprintf(stderr, "          AccurateRip: no match among %u "
                                "rips\n", ar.total);
            else
                fprintf(stderr, "          AccurateRip: not in the "
                                "database\n");
        }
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

    /* The pregaps, for the cue sheet (a drive's from its Q sub-channel). */
    if (ret == EXIT_SUCCESS && !r->to_stdout) {
        madrip_read_options ro;
        madrip_read_options_init(&ro);
        ro.max_retries = o->retries;
        if (madrip_read_pregaps(r->drive, &r->toc, &ro, &err) != MADRIP_OK)
            fprintf(stderr, "madrip: %s; the cue sheet will lack them\n",
                    err.message);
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

    if (ret == EXIT_SUCCESS)
        ret = lookup_all(o, r->drive, &r->toc, &r->found);
    if (ret == EXIT_SUCCESS)
        r->release = choose_release(o, &r->found, &ret);
    if (ret == EXIT_SUCCESS && r->release && !o->quiet)
        fprintf(stderr, "Release: %s [%s]\n",
                madrip_release_description(r->release),
                madrip_release_provider(r->release));

    if (ret == EXIT_SUCCESS)
        r->ar = fetch_accuraterip(o, &r->toc);
    if (ret == EXIT_SUCCESS)
        ret = resolve_offset(o, r->drive, &r->toc, r->ar, &r->offset,
                             r->offset_source, sizeof(r->offset_source));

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
    madrip_gain album = {0};
    bool album_gain = false;
    if (ret == EXIT_SUCCESS && r->rg && r->ripped_count) {
        album_gain = true;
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

    /* A cue sheet needs every track of the audio session. */
    if (ret == EXIT_SUCCESS) {
        bool whole = true;
        int audio_end = -1;
        for (int i = 0; i < r->toc.track_count; i++) {
            if (r->toc.tracks[i].audio)
                audio_end = i;
            else if (audio_end >= 0)
                break;
        }
        for (int i = 0; i <= audio_end; i++)
            if (r->toc.tracks[i].audio && !selected[r->toc.tracks[i].number])
                whole = false;
        if (inexact || r->ripped_count == 0)
            whole = whole && r->ripped_count > 0;
        ret = write_reports(r, &album, album_gain, whole);
    }

    for (int i = 0; i < r->ripped_count; i++) {
        madrip_tags_free(r->ripped[i].tags);
        for (size_t k = 0; k < MAX_FORMATS; k++)
            free(r->ripped[i].paths[k]);
    }
    for (size_t i = 0; i < r->output_count; i++)
        madrip_output_free(r->outputs[i]);
    if (ret == EXIT_SUCCESS && (r->checked || r->silent) && !o->quiet)
        fprintf(stderr, "AccurateRip: %d of %d tracks accurate%s\n",
                r->accurate, r->checked, silence_note(r->silent));
    madrip_accuraterip_free(r->ar);
    madrip_template_free(r->naming);
    madrip_replaygain_free(r->rg);
    found_free(&r->found);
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

/* --------------------------------------------------------------------- */
/* The configuration file                                                 */

/* @s in lower case, into @out, for the words the configuration takes in
 * any case. */
static const char *lowered(const char *s, char *out, size_t size)
{
    size_t i = 0;
    for (; s[i] && i < size - 1; i++)
        out[i] = (char)tolower((unsigned char)s[i]);
    out[i] = '\0';
    return out;
}

static void config_warning(void *opaque, const char *message)
{
    (void)opaque;
    fprintf(stderr, "madrip: warning: %s\n", message);
}

/* Which configuration file to read: --config's, else the first there of
 * the one next to the program, the user's and the system's
 * (malloc'd; NULL if there is none). */
static char *config_to_read(const struct options *o,
                            madrip_config_place *place, bool *given)
{
    *given = o->config_path != NULL;
    if (*given) {
        char *p = malloc(strlen(o->config_path) + 1);
        if (p)
            strcpy(p, o->config_path);
        return p;
    }
    madrip_error err;
    char *dir = NULL, *path = NULL;
    if (madrip_program_dir(&dir, &err) != MADRIP_OK)
        dir = NULL; /* then not next to the program */
    if (madrip_config_find(dir, &path, place, &err) != MADRIP_OK)
        fprintf(stderr, "madrip: %s\n", err.message);
    free(dir);
    return path;
}

/* A path setting, "~/" expanded, kept in o->owned[@slot]. */
static const char *setting_path(struct options *o, size_t slot,
                                const char *section, const char *key)
{
    madrip_error err;
    char *path = NULL;
    if (madrip_settings_get_path(o->rip_settings, section, key, &path, &err) !=
        MADRIP_OK) {
        fprintf(stderr, "madrip: %s\n", err.message);
        return madrip_settings_get(o->rip_settings, section, key, NULL);
    }
    free(o->owned[slot]);
    o->owned[slot] = path;
    return path;
}

/* Put one option given on the command line over the file. */
static bool override(struct options *o, const char *section, const char *key,
                     const char *value)
{
    madrip_error err;
    if (madrip_settings_override(o->rip_settings, o->ctx, section, key, value,
                                 &err) == MADRIP_OK)
        return true;
    /* Named as it was given: the option, not the setting. */
    const madrip_config_key *k = madrip_config_schema_find(section, key);
    if (k)
        fprintf(stderr, "madrip: %.*s: %s\n",
                (int)strcspn(k->option, ","), k->option, err.message);
    else
        fprintf(stderr, "madrip: %s\n", err.message);
    return false;
}

static const char *tri(int value)
{
    return value < 0 ? NULL : value ? "true" : "false";
}

/* The settings: the configuration file, the command line over it, the
 * defaults under both; then what the rest of madrip reads, from them. */
static int load_settings(struct options *o)
{
    madrip_error err;
    if (madrip_settings_new(&o->rip_settings, &err) != MADRIP_OK) {
        fprintf(stderr, "madrip: %s\n", err.message);
        return EXIT_FAILURE;
    }
    if (!o->no_config &&
        madrip_settings_load(o->rip_settings, o->config_path, o->ctx,
                             config_warning, NULL, &err) != MADRIP_OK) {
        fprintf(stderr, "madrip: %s\n", err.message);
        return EXIT_USAGE;
    }

    /* The options given. */
    static const char *const levels[] = {
        [MADRIP_PARANOIA_OFF] = "off",
        [MADRIP_PARANOIA_OVERLAP] = "overlap",
        [MADRIP_PARANOIA_FULL] = "full",
    };
    char retries[16], verbose[16];
    snprintf(retries, sizeof(retries), "%d", o->retries);
    long v = madrip_settings_get_int(o->rip_settings, "cli", "verbose", 0) +
             o->verbose; /* each -v adds one */
    snprintf(verbose, sizeof(verbose), "%d", v < 0 ? 0 : v > 2 ? 2 : (int)v);
    const struct {
        const char *section, *key, *value;
    } given[] = {
        {"drive", "device", o->device},
        {"drive", "offset", o->offset},
        {"drive", "paranoia", o->paranoia >= 0 ? levels[o->paranoia] : NULL},
        {"drive", "retries", o->retries ? retries : NULL},
        {"output", "directory", o->output},
        {"output", "format", o->formats},
        {"output", "naming", o->naming},
        {"output", "album-naming", o->album_naming},
        {"metadata", "providers", o->metadata},
        {"accuraterip", "enabled", tri(o->accuraterip)},
        {"accuraterip", "server", o->accuraterip_server},
        {"replaygain", "enabled", tri(o->replaygain)},
        {"replaygain", "peak",
         o->true_peak < 0 ? NULL : o->true_peak ? "true" : "sample"},
        {"cli", "quiet", tri(o->quiet)},
        {"cli", "verbose", o->verbose ? verbose : NULL},
    };
    for (size_t i = 0; i < sizeof(given) / sizeof(given[0]); i++)
        if (given[i].value &&
            !override(o, given[i].section, given[i].key, given[i].value))
            return EXIT_USAGE;

    /* -O FORMAT:NAME=VALUE and -M PROVIDER:NAME=VALUE. */
    for (int pass = 0; pass < 2; pass++) {
        int count = pass ? o->provider_setting_count : o->setting_count;
        for (int i = 0; i < count; i++) {
            const char *s = pass ? o->provider_settings[i] : o->settings[i];
            char name[32], option[64], section[48];
            const char *value;
            if (!split_setting(s, name, sizeof(name), option, sizeof(option),
                               &value)) {
                fprintf(stderr, "madrip: %s takes %s:NAME=VALUE, not "
                                "\"%s\"\n", pass ? "-M" : "-O",
                        pass ? "PROVIDER" : "FORMAT", s);
                return EXIT_USAGE;
            }
            snprintf(section, sizeof(section), "%s.%s",
                     pass ? "metadata" : "format", name);
            if (madrip_settings_override(o->rip_settings, o->ctx, section, option,
                                         value, &err) != MADRIP_OK) {
                fprintf(stderr, "madrip: %s %s: %s\n", pass ? "-M" : "-O", s,
                        err.message);
                return EXIT_USAGE;
            }
        }
    }
    /* -T KEY=VALUE, over the file's tags. */
    const char *key, *value;
    for (size_t i = 0; madrip_tags_at(o->tags, i, &key, &value); i++) {
        if (!madrip_settings_add_tag(o->rip_settings, key, value)) {
            fprintf(stderr, "madrip: out of memory\n");
            return EXIT_FAILURE;
        }
    }

    /* What the rest of madrip reads. */
    const madrip_settings *st = o->rip_settings;
    madrip_setting_source source;
    char word[16];
    o->device = setting_path(o, 0, "drive", "device");
    o->offset = madrip_settings_get(st, "drive", "offset", NULL);
    const char *level = madrip_settings_get(st, "drive", "paranoia", NULL);
    o->paranoia = -1; /* by the drive */
    if (level)
        parse_level(lowered(level, word, sizeof(word)), &o->paranoia);
    o->retries = (int)madrip_settings_get_int(st, "drive", "retries", 20);
    o->output = setting_path(o, 1, "output", "directory");
    o->formats = madrip_settings_get(st, "output", "format", NULL);
    o->naming = madrip_settings_get(st, "output", "naming", NULL);
    o->album_naming = madrip_settings_get(st, "output", "album-naming", NULL);
    o->metadata = madrip_settings_get(st, "metadata", "providers", &source);
    o->metadata_by_default = source == MADRIP_SETTING_DEFAULT;
    o->accuraterip = madrip_settings_get_bool(st, "accuraterip", "enabled");
    o->accuraterip_server = madrip_settings_get(st, "accuraterip", "server",
                                                NULL);
    o->replaygain = madrip_settings_get_bool(st, "replaygain", "enabled");
    const char *peak = madrip_settings_get(st, "replaygain", "peak", NULL);
    o->true_peak = strcmp(lowered(peak, word, sizeof(word)), "sample") != 0;
    o->quiet = madrip_settings_get_bool(st, "cli", "quiet");
    o->verbose = (int)madrip_settings_get_int(st, "cli", "verbose", 0);
    return EXIT_SUCCESS;
}

/* "format.flac.compression-level" into its section and key, at the last
 * dot. */
static bool split_key(const char *s, char *section, size_t size,
                      const char **key)
{
    const char *dot = strrchr(s, '.');
    if (!dot || dot == s || !dot[1] || (size_t)(dot - s) >= size) {
        fprintf(stderr, "madrip: \"%s\" is not SECTION.KEY, such as "
                        "output.format\n", s);
        return false;
    }
    memcpy(section, s, (size_t)(dot - s));
    section[dot - s] = '\0';
    *key = dot + 1;
    return true;
}

/* @text, indented, in lines of at most 78 columns. */
static void print_wrapped(const char *words, int indent)
{
    int column = 0;
    for (const char *p = words; *p;) {
        while (*p == ' ')
            p++;
        size_t n = strcspn(p, " ");
        if (!n)
            break;
        if (column && column + 1 + (int)n > 78) {
            printf("\n");
            column = 0;
        }
        if (!column)
            column = printf("%*s", indent, "");
        else
            column += printf(" ");
        column += printf("%.*s", (int)n, p);
        p += n;
    }
    if (column)
        printf("\n");
}

/* Every setting the configuration can hold, what it is set to, and what
 * else the file holds. */
static void print_config(const madrip_config *c, const char *path,
                         const char *where)
{
    printf("# %s (%s)\n", path, where);
    for (size_t i = 0; madrip_config_schema(i); i++) {
        const madrip_config_key *k = madrip_config_schema(i);
        const char *v = madrip_config_get(c, k->section, k->key);
        printf("\n%s.%s", k->section, k->key);
        if (v)
            printf(" = %s\n", v);
        else if (k->fallback)
            printf(" = %s  (the default)\n", k->fallback);
        else
            printf("  (not set)\n");
        char about[512];
        snprintf(about, sizeof(about), "%s: %s", k->option, k->description);
        print_wrapped(about, 4);
    }
    /* Formats' and providers' options, tags, and what madrip does not
     * know. */
    bool header = false;
    const char *section;
    for (size_t s = 0; (section = madrip_config_section(c, s)); s++) {
        const char *key, *value;
        for (size_t i = 0; madrip_config_entry(c, section, i, &key, &value,
                                               NULL);
             i++) {
            if (madrip_config_schema_find(section, key))
                continue;
            if (!header) {
                printf("\n# Options of formats and metadata providers "
                       "(madrip formats lists them), and tags\n");
                header = true;
            }
            printf("%s.%s = %s\n", section, key, value);
        }
    }
}

/* madrip config [path | list | get KEY | set KEY VALUE | add KEY VALUE |
 * unset KEY] */
static int cmd_config(struct options *o, int argc, char **argv)
{
    madrip_error err;
    if (o->no_config) {
        fprintf(stderr, "madrip: config: --no-config leaves no "
                        "configuration file to work on\n");
        return EXIT_USAGE;
    }
    /* Read the file in use; write it too, unless it is the system's,
     * which is not the user's to change: then the user's, starting from
     * it.  With none, the user's, which saving makes. */
    bool given;
    madrip_config_place place = MADRIP_CONFIG_USER;
    char *found = config_to_read(o, &place, &given);
    char *default_path = NULL;
    if (!found || (!given && place == MADRIP_CONFIG_SYSTEM)) {
        if (madrip_config_user_path(&default_path, &err) != MADRIP_OK) {
            fprintf(stderr, "madrip: %s\n", err.message);
            free(found);
            return EXIT_FAILURE;
        }
    }
    const char *read_path = found ? found : default_path;
    const char *path = default_path ? default_path : found;
    const char *where = given                          ? "given"
                        : !found                       ? "not there yet"
                        : place == MADRIP_CONFIG_PROGRAM ? "next to madrip"
                        : place == MADRIP_CONFIG_USER  ? "yours"
                                                       : "the system's";

    const char *verb = argc ? argv[0] : "list";
    int args = strcmp(verb, "get") == 0 || strcmp(verb, "unset") == 0   ? 1
               : strcmp(verb, "set") == 0 || strcmp(verb, "add") == 0 ? 2
                                                                        : 0;
    bool known = args || strcmp(verb, "list") == 0 ||
                 strcmp(verb, "path") == 0;
    if (!known || (argc && argc != 1 + args)) {
        fprintf(stderr, known ? "madrip: config %s takes %d argument%s\n"
                              : "madrip: config: unknown action \"%s\"\n",
                verb, args, args == 1 ? "" : "s");
        free(found);
        free(default_path);
        return EXIT_USAGE;
    }
    if (strcmp(verb, "path") == 0) {
        /* The file madrip reads, or where one would go. */
        printf("%s\n", read_path);
        free(found);
        free(default_path);
        return EXIT_SUCCESS;
    }

    madrip_config *c = NULL;
    if (madrip_config_load(read_path, true, &c, &err) != MADRIP_OK) {
        fprintf(stderr, "madrip: %s\n", err.message);
        free(found);
        free(default_path);
        return EXIT_USAGE;
    }
    int ret = EXIT_SUCCESS;
    char section[128];
    const char *key = NULL;
    if (args && !split_key(argv[1], section, sizeof(section), &key)) {
        ret = EXIT_USAGE;
    } else if (strcmp(verb, "list") == 0) {
        print_config(c, read_path, where);
    } else if (strcmp(verb, "get") == 0) {
        const char *v = madrip_config_get(c, section, key);
        if (v)
            printf("%s\n", v);
        else
            ret = EXIT_FAILURE; /* not set, as git config says */
    } else {
        const char *value = args == 2 ? argv[2] : NULL;
        madrip_status st = MADRIP_OK;
        if (value)
            st = madrip_config_check_value(o->ctx, section, key, value, &err);
        if (st == MADRIP_OK)
            st = strcmp(verb, "add") == 0
                     ? madrip_config_add(c, section, key, value, &err)
                     : madrip_config_set(c, section, key, value, &err);
        if (st == MADRIP_OK)
            st = madrip_config_save(c, path, &err);
        if (st == MADRIP_OK && found && path != found)
            fprintf(stderr, "madrip: config: wrote %s, from the system's "
                            "%s, which it now stands for\n", path, found);
        if (st != MADRIP_OK) {
            fprintf(stderr, "madrip: %s\n", err.message);
            ret = st == MADRIP_ERR_INVALID_ARGUMENT ? EXIT_USAGE
                                                    : EXIT_FAILURE;
        }
    }
    madrip_config_free(c);
    free(found);
    free(default_path);
    return ret;
}

static int run(int argc, char **argv, struct options *o)
{
    const char *command = NULL;
    int rest = argc;
    if (argc > 1 && strcmp(argv[1], "check-log") == 0)
        return cmd_check_log(argc, argv, 2);

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v;
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            usage(stdout);
            return EXIT_SUCCESS;
        } else if (strcmp(a, "-V") == 0 || strcmp(a, "--version") == 0) {
            printf("madrip %s\n", madrip_version());
            return EXIT_SUCCESS;
        } else if (strcmp(a, "-q") == 0 || strcmp(a, "--quiet") == 0) {
            o->quiet = 1;
        } else if (strcmp(a, "--no-quiet") == 0) {
            o->quiet = 0;
        } else if (take(argc, argv, &i, NULL, "--config", &v)) {
            o->config_path = v;
            o->no_config = false;
        } else if (strcmp(a, "--no-config") == 0) {
            o->no_config = true;
            o->config_path = NULL;
        } else if (strcmp(a, "-v") == 0 || strcmp(a, "--verbose") == 0) {
            o->verbose++;
        } else if (strcmp(a, "-vv") == 0) {
            o->verbose += 2;
        } else if (strcmp(a, "--no-accuraterip") == 0) {
            o->accuraterip = 0;
        } else if (strcmp(a, "--accuraterip") == 0) {
            o->accuraterip = 1;
        } else if (take(argc, argv, &i, NULL, "--offset", &v)) {
            o->offset = v;
        } else if (take(argc, argv, &i, NULL, "--accuraterip-server", &v)) {
            o->accuraterip_server = v;
        } else if (strcmp(a, "--no-replaygain") == 0) {
            o->replaygain = 0;
        } else if (strcmp(a, "--replaygain") == 0) {
            o->replaygain = 1;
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
        } else if (take(argc, argv, &i, NULL, "--album-naming", &v)) {
            o->album_naming = v;
        } else if (take(argc, argv, &i, "-n", "--naming", &v)) {
            o->naming = v;
        } else if (take(argc, argv, &i, "-m", "--metadata", &v)) {
            o->metadata = v;
        } else if (take(argc, argv, &i, "-M", "--metadata-option", &v)) {
            if (o->provider_setting_count == MAX_SETTINGS) {
                fprintf(stderr, "madrip: too many -M\n");
                return EXIT_USAGE;
            }
            o->provider_settings[o->provider_setting_count++] = v;
        } else if (take(argc, argv, &i, NULL, "--release", &v)) {
            char *end;
            long n = strtol(v, &end, 10);
            if (*v == '\0' || *end || n < 1 || n > 1000) {
                fprintf(stderr, "madrip: bad release number \"%s\"\n", v);
                return EXIT_USAGE;
            }
            o->release = (int)n;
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
            if (strcmp(a, "config") == 0) {
                /* What follows is the command's: a value may start with
                 * '-' (an offset, say). */
                rest = i + 1;
                break;
            }
        } else {
            fprintf(stderr, "madrip: unexpected \"%s\"\n", a);
            return EXIT_USAGE;
        }
    }

    if (!command) {
        usage(stderr);
        return EXIT_USAGE;
    }
    if (strcmp(command, "config") == 0)
        return cmd_config(o, argc - rest, argv + rest);
    int st = load_settings(o);
    if (st != EXIT_SUCCESS)
        return st;

    log_verbosity = o->verbose;
    madrip_ctx_set_log_handler(o->ctx, log_message, NULL);

    signal(SIGINT, on_signal);
#ifdef SIGTERM
    signal(SIGTERM, on_signal);
#endif

    if (strcmp(command, "drives") == 0)
        return cmd_drives(o);
    if (strcmp(command, "formats") == 0)
        return cmd_formats();
    if (strcmp(command, "toc") == 0)
        return cmd_toc(o);
    if (strcmp(command, "lookup") == 0)
        return cmd_lookup(o);
    if (strcmp(command, "offset") == 0)
        return cmd_offset(o);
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
    o.replaygain = -1;
    o.accuraterip = -1;
    o.true_peak = -1;
    o.quiet = -1;
    madrip_error err;
    if (madrip_ctx_new(&o.ctx, &err) != MADRIP_OK) {
        fprintf(stderr, "madrip: %s\n", err.message);
        return EXIT_FAILURE;
    }
    if (!(o.tags = madrip_tags_new())) {
        fprintf(stderr, "madrip: out of memory\n");
        madrip_ctx_free(o.ctx);
        return EXIT_FAILURE;
    }
    int ret = run(argc, argv, &o);
    madrip_tags_free(o.tags);
    madrip_settings_free(o.rip_settings);
    for (size_t i = 0; i < sizeof(o.owned) / sizeof(o.owned[0]); i++)
        free(o.owned[i]);
    madrip_ctx_free(o.ctx);
    return ret;
}
