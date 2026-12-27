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
#define _XOPEN_SOURCE 700 /* fileno, isatty, mkdir, realpath */
#endif

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <locale.h>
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
#include <windows.h>
#include <shellapi.h>
#define isatty _isatty
#define fileno _fileno
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <madrip-app/madrip-app.h>
#include <madrip/repair.h>
#include <madrip/watch.h>

#include "watchqueue.h"

/* Messages in the process's language: gettext's "madrip" domain, where
 * this build has it (MADRIP_CLI_NLS), else English.  _() translates,
 * N_() marks one for xgettext to translate later, P_() is a message with
 * its plural, for @n. */
#ifdef MADRIP_CLI_NLS
#include <libintl.h>
#define _(text) dgettext("madrip", text)
#define P_(singular, plural, n)                                                \
    dngettext("madrip", singular, plural, (unsigned long)(n))
#else
#define _(text) (text)
#define P_(singular, plural, n) ((n) == 1 ? (singular) : (plural))
#endif
#define N_(text) text

/* The process's language for messages, and its translations' place:
 * libmadrip's (madrip_translations_dir()), beside it in a package.
 * Numbers and letters' case in what libmadrip writes do not follow the
 * locale (madrip_fixed()). */
static void use_locale(void)
{
    setlocale(LC_ALL, "");
#ifdef MADRIP_CLI_NLS
    const char *dir = madrip_translations_dir();
#if defined(_WIN32) && defined(LIBINTL_VERSION) && LIBINTL_VERSION >= 0x001400
    wchar_t wide[MAX_PATH + 32];
    if (MultiByteToWideChar(CP_UTF8, 0, dir, -1, wide, MAX_PATH + 32) > 0)
        wbindtextdomain("madrip", wide);
    else
        bindtextdomain("madrip", dir);
#else
    bindtextdomain("madrip", dir);
#endif
    bind_textdomain_codeset("madrip", "UTF-8");
#endif
}

#ifndef _WIN32
#include <poll.h>
#endif

enum { EXIT_USAGE = 2, EXIT_INEXACT = 3, EXIT_CANNOT = 4 };

/* printf's formats are C99's: GCC checks MinGW's printf against
 * Microsoft's instead (no %zu) unless told gnu_printf, which is what
 * __USE_MINGW_ANSI_STDIO (meson.build) gives at run time. */
#if defined(__MINGW32__) && !defined(__clang__)
#define MADRIP_CLI_PRINTF(f, a) __attribute__((format(gnu_printf, f, a)))
#elif defined(__GNUC__)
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
    const char *after;                  /* --after COMMAND */
    const char *settings[MAX_SETTINGS]; /* -O FORMAT:NAME=VALUE */
    int setting_count;
    madrip_tags *tags;                  /* -T KEY=VALUE */
    const char *track_tags[MAX_SETTINGS]; /* --track-tag N:KEY=VALUE */
    int track_tag_count;
    const char *metadata;               /* providers, or "none" */
    const char *provider_settings[MAX_SETTINGS]; /* -M PROVIDER:N=V */
    int provider_setting_count;
    int release;                        /* --release N, 0: pick */
    const char *search_artist;          /* --search-artist */
    const char *search_title;           /* --search-title */
    const char *offset;                 /* --offset N or auto */
    const char *accuraterip_server;     /* NULL: the real one */
    const char *ctdb_server;            /* NULL: the real one */
    const char *ctdb_parity_server; /* NULL: the real one */
    int single_file;                    /* -1, 0 or 1: --[no-]single-file */
    int overwrite; /* -1, 0 or 1: --[no-]overwrite */
    int resume;    /* -1, 0 or 1: --[no-]resume */
    const char *verify;                 /* --verify LIST */
    const char *verify_methods;         /* [verify] methods, as read */
    const char *verify_cue;             /* madrip verify CUE */
    const char *verify_log;             /* --log FILE */
    const char *repair_cue;             /* madrip repair CUE */
    bool offset_save; /* madrip offset --save */
    bool watch_rip; /* madrip watch --rip */
    bool watch_eject; /* --eject, with it */
    bool output_given;                  /* -o: not the setting's */
    const char *deemphasis;             /* --deemphasis */
    const char *data_tracks;            /* --data-tracks */
    int cover_art;                      /* -1, 0 or 1, as below */
    int offline;                        /* -1, 0 or 1 */
    const char *timeout;                /* --timeout, seconds */
    int cover_embed;
    const char *cover_size;             /* --cover-size */
    const char *cover_file;             /* --cover-file */
    const char *cover_server;           /* --cover-art-server */
    madrip_paranoia paranoia; /* AUTO: by the drive */
    int retries;                        /* 0: the default */
    int plain_first;                    /* -1, 0 or 1: --[no-]plain-first */
    int repair; /* -1, 0 or 1: --[no-]repair */
    bool test; /* --test: read and check only */
    const char *speed;                  /* --speed */
    const char *paranoia_speed;         /* --paranoia-speed */
    const char *secure_read; /* --secure-read */
    const char *passes; /* --passes */
    int verbose;
    /* -1 until the command line or the configuration says; then 0 or 1. */
    int replaygain;
    int true_peak;
    int quiet;

    bool metadata_by_default;           /* not chosen: skip unbuilt ones */

    /* The settings: the configuration file under the options. */
    const char *config_path;            /* --config FILE */
    bool no_config;                     /* --no-config */
    madrip_settings *rip_settings; /* the latest: after any saved */
    madrip_settings *first_settings; /* what the fields above point into */
};

static volatile sig_atomic_t interrupted;

static void on_signal(int sig)
{
    (void)sig;
    interrupted = 1;
}

/* A path as a cue sheet or a log has it, for a terminal, which would obey
 * the control characters in it: '?' for each.  Good for the next call
 * alone. */
static const char *shown(const char *path)
{
    static char out[4096];
    snprintf(out, sizeof(out), "%s", path ? path : "");
    for (unsigned char *p = (unsigned char *)out; *p; p++) {
        if (*p < 0x20 || *p == 0x7f)
            *p = '?';
        else if (p[0] == 0xC2 && p[1] >= 0x80 && p[1] < 0xA0)
            p[0] = p[1] = '?';
    }
    return out;
}

static int log_verbosity;
static bool log_quiet; /* the session's information too */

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

/* After a usage error, on standard error: where the help is. */
static void try_help(void)
{
    fputs(_("Try 'madrip --help' for more information.\n"), stderr);
}

/* madrip --help: on standard output, a message for each command, option
 * and paragraph, as GNU's programs have it, for translators to take one
 * at a time. */
static void usage(void)
{
    fputs(_("Usage: madrip [OPTIONS] COMMAND\n"
            "\n"),
          stdout);
    fputs(_("Commands:\n"), stdout);
    fputs(_("  drives          list the CD drives\n"), stdout);
    fputs(_("  toc             print the disc's table of contents\n"), stdout);
    fputs(_("  eject           open the drive's tray\n"), stdout);
    fputs(_("  rip             read audio tracks to files\n"), stdout);
    fputs(_("  lookup          look the disc up and show what is found\n"),
          stdout);
    fputs(_("  offset          find the drive's read offset\n"), stdout);
    fputs(_("  verify CUE      verify a rip from its files, as its cue sheet\n"
            "                  has them, against AccurateRip and the CTDB\n"
            "                  (the disc's TOC from the rip log beside it,\n"
            "                  or --log's)\n"),
          stdout);
    fputs(_("  repair CUE -o DIR\n"
            "                  repair a rip from the CTDB's parity data into\n"
            "                  DIR, leaving the rip as it is\n"),
          stdout);
    fputs(_("  watch           print discs put in and taken out, and drives\n"
            "                  plugged in and unplugged, as they are, till\n"
            "                  Ctrl-C; with --rip, rip each disc put in (one\n"
            "                  already in first) as rip does\n"),
          stdout);
    fputs(_("  check-log LOG.. check the checksum that ends madrip's logs\n"),
          stdout);
    fputs(_("  config [ACTION] show or change the configuration file: list\n"
            "                  (the default), path, get KEY, set KEY VALUE,\n"
            "                  add KEY VALUE (another tag), unset KEY; a KEY\n"
            "                  is SECTION.NAME, such as output.format\n"),
          stdout);
    fputs(
        _("  formats         list the output formats and metadata providers,\n"
          "                  with their options\n"
          "\n"),
        stdout);
    fputs(_("Options:\n"), stdout);
    fputs(_("  -d, --device DEV      drive or disc image (.cue, .bin, .toc, "
            ".nrg);\n"
            "                        the default drive if not given\n"),
          stdout);
    fputs(
        _("  -t, --tracks LIST     tracks to rip, such as 1,3-5 (default: all\n"
          "                        audio tracks)\n"),
        stdout);
    fputs(
        _("  -f, --format LIST     formats to write, all at once, such as\n"
          "                        flac,wav (default: flac); pcm is the audio\n"
          "                        exactly as read\n"),
        stdout);
    fputs(_("  -O, --option F:N=V    set format F's option N to V, such as\n"
            "                        flac:compression-level=5\n"),
          stdout);
    fputs(
        _("  -o, --output DIR      directory for the files (output.directory,\n"
          "                        which has no default), with a subdirectory\n"
          "                        per format when there are several; - "
          "writes\n"
          "                        one format to standard output\n"),
        stdout);
    fputs(
        _("  -n, --naming TEMPLATE the files' names, in foobar2000's title\n"
          "                        formatting, '/' between directories\n"
          "                        (default: Artist - Album (1998) [CD FLAC]\n"
          "                        {Label CAT 1}/07 - Title, what is not\n"
          "                        known left out; see madrip(1))\n"),
        stdout);
    /* xgettext:no-c-format */
    fputs(_("      --album-naming T  the cue sheet's and log's names, next to\n"
            "                        the first track (default: %album artist%\n"
            "                        - %album%, or Unknown Album [disc ID])\n"),
          stdout);
    fputs(
        _("      --after COMMAND   run COMMAND through the shell after each\n"
          "                        rip, MADRIP_DIR, MADRIP_LOG, MADRIP_FILES\n"
          "                        and more in its environment\n"),
        stdout);
    fputs(
        _("      --deemphasis MODE  pre-emphasised audio: auto (the default)\n"
          "                        de-emphasises flagged tracks, never keeps\n"
          "                        them as read, force does every track\n"),
        stdout);
    fputs(
        _("      --data-tracks MODE  data tracks: none (the default), raw\n"
          "                        (every 2352-byte sector, a .bin), iso (the\n"
          "                        file system, an .iso that mounts) or\n"
          "                        directory (its files, copied out)\n"),
        stdout);
    fputs(
        _("      --[no-]single-file  one file per format for the whole disc,\n"
          "                        named as the cue sheet, or one per track\n"
          "                        (the default)\n"),
        stdout);
    fputs(_("      --test            read and check the disc as a rip would,\n"
            "                        secure reads included, writing nothing\n"
            "                        (the reads' temporary files go to -o's\n"
            "                        directory, and are removed)\n"),
          stdout);
    fputs(_("      --[no-]overwrite  write over a rip's files already there,\n"
            "                        or leave them, the disc not ripped (the\n"
            "                        default)\n"),
          stdout);
    fputs(
        _("      --[no-]resume     go on with a rip that was stopped: keep\n"
          "                        the tracks whose lossless files the\n"
          "                        databases vouch for, rip the rest again\n"),
        stdout);
    fputs(_("  -T, --tag KEY=VALUE   tag every track, such as ARTIST=Someone; "
            "it\n"
            "                        overrides what the metadata says\n"),
          stdout);
    fputs(_("      --track-tag N:KEY=VALUE  tag track N so, over everything;\n"
            "                        an empty VALUE takes the tag out\n"),
          stdout);
    fputs(_("  -m, --metadata LIST   where to look the disc up, in order "
            "(default:\n"
            "                        musicbrainz,cdtext,ctdb), or none\n"),
          stdout);
    fputs(_("  -M, --metadata-option P:N=V  set provider P's option N to V, "
            "such\n"
            "                        as musicbrainz:server=https://...\n"),
          stdout);
    fputs(
        _("      --release N       use the Nth release lookup shows (default:\n"
          "                        asked at a terminal if several are found,\n"
          "                        else the first that matches the disc ID)\n"),
        stdout);
    fputs(
        _("      --search-artist NAME, --search-title TITLE  also search\n"
          "                        MusicBrainz by them (lookup lists what is\n"
          "                        found after the rest; --release picks)\n"),
        stdout);
    fputs(
        _("      --offset N|auto   the drive's read offset in samples "
          "(default:\n"
          "                        auto, from AccurateRip's list of drives or\n"
          "                        found from the disc; 0 for images)\n"),
        stdout);
    printf(
        _("      --verify LIST     how to verify each track, in order, until\n"
          "                        one vouches for it: accuraterip, ctdb, or\n"
          "                        none (default: %s)\n"),
        MADRIP_VERIFY_DEFAULT);
    fputs(_("      --[no-]repair     repair tracks the CTDB contradicts from "
            "its\n"
            "                        parity data as the rip ends (default),\n"
            "                        for lossless rips\n"),
          stdout);
    fputs(
        _("      --ctdb-server URL  another CTDB server than\n"
          "                        https://db.cue.tools\n"
          "      --ctdb-parity-server URL  where its parity data is, if not "
          "at\n"
          "                        https://s3.amazonaws.com/p.cuetools.net\n"),
        stdout);
    fputs(_("  -p, --paranoia LEVEL  off, overlap or full (default: full for\n"
            "                        drives, off for images)\n"),
          stdout);
    fputs(_("  -r, --retries N       retries of a bad sector (default: 20)\n"),
          stdout);
    fputs(_("      --speed N|max|auto  how fast the drive reads, in times a "
            "CD's\n"
            "                        speed (default: auto, as the drive is)\n"),
          stdout);
    fputs(_("      --paranoia-speed N|max|same  how fast paranoia reads "
            "(default:\n"
            "                        same)\n"),
          stdout);
    fputs(
        _("      --[no-]plain-first  read a track the databases know without\n"
          "                        paranoia first, which is fast, and again\n"
          "                        only if they do not vouch for it (default;\n"
          "                        re-read reads every track plainly first)\n"),
        stdout);
    fputs(
        _("      --secure-read paranoia|re-read  how a track no database\n"
          "                        vouches for is read again, after the\n"
          "                        disc's first pass: with paranoia, or\n"
          "                        plainly and compared, as EAC's Test &\n"
          "                        Copy, then only the sectors that differ\n"
          "                        read again (paranoia if they never agree;\n"
          "                        the default)\n"),
        stdout);
    printf(
        _("      --passes N|auto   reads that must agree, the first pass's\n"
          "                        counted (1 to %d; auto: 1 for paranoia, 2\n"
          "                        for re-read)\n"),
        MADRIP_PASSES_MAX);
    fputs(_("      --[no-]cover-art  fetch the front cover from the Cover Art\n"
            "                        Archive (the default) or not\n"),
          stdout);
    fputs(
        _("      --cover-size N    250, 500 (the default), 1200 or original\n"),
        stdout);
    fputs(_("      --[no-]cover-embed  embed it in FLAC, Opus and MP3 (the\n"
            "                        default) or not\n"),
          stdout);
    fputs(
        _("      --cover-file NAME save it beside the log as NAME.jpg or .png\n"
          "                        (default: cover; empty: not saved)\n"),
        stdout);
    fputs(
        _("      --[no-]replaygain  measure and tag ReplayGain (the default)\n"
          "                        or not\n"),
        stdout);
    fputs(_("      --peak KIND       true (default) or sample: the ReplayGain\n"
            "                        peak to tag\n"),
          stdout);
    fputs(
        _("      --[no-]offline    ask nothing of the network: CD-Text and\n"
          "                        the drive's own offset only (--no-offline:\n"
          "                        online, the default)\n"),
        stdout);
    fputs(
        _("      --timeout SECONDS  how long to wait for a server, to connect\n"
          "                        and while nothing comes (default: 30)\n"),
        stdout);
    fputs(_("      --log FILE        verify: the rip's log, if not the one\n"
            "                        beside the cue sheet\n"),
          stdout);
    fputs(_("      --save            offset: save the offset found as the\n"
            "                        drive's own, [drive.MODEL] offset\n"),
          stdout);
    fputs(_("      --rip             watch: rip each disc put in\n"), stdout);
    fputs(
        _("      --eject           watch --rip: eject each disc once ripped,\n"
          "                        for the next\n"),
        stdout);
    fputs(_("  -q, --quiet           no progress (--no-quiet: progress)\n"),
          stdout);
    fputs(_("  -v, --verbose         more messages; twice for debugging\n"),
          stdout);
    fputs(_("  -h, --help            this help\n"), stdout);
    fputs(_("  -V, --version         the version, and the libraries'\n"),
          stdout);
    fputs(
        _("      --config FILE     the configuration file to read, in place\n"
          "                        of the first there of madrip.conf next to\n"
          "                        madrip, yours and the system's (madrip\n"
          "                        config path shows which)\n"),
        stdout);
    fputs(_("      --no-config       read no configuration file\n"), stdout);
    fputs(
        _("\n"
          "Each option but -t, --release, -T, --rip and --eject has a setting\n"
          "in the configuration file, which the options given override; and\n"
          "its [tags] tag every rip, under -T.  madrip config lists them.\n"),
        stdout);
}

/* --------------------------------------------------------------------- */

static void print_duration(int32_t sectors)
{
    int32_t s = sectors / MADRIP_SECTORS_PER_SECOND;
    printf("%02d:%02d.%02d", s / 60, s % 60,
           sectors % MADRIP_SECTORS_PER_SECOND);
}

static int cmd_eject(const struct options *o)
{
    madrip_error err;
    madrip_status st = madrip_drive_eject(o->ctx, o->device, &err);
    if (st != MADRIP_OK) {
        fprintf(stderr, _("madrip: %s\n"), err.message);
        return st == MADRIP_ERR_UNSUPPORTED ? EXIT_USAGE : EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

static int open_drive(const struct options *o, madrip_drive **drive)
{
    madrip_error err;
    if (!(*drive = madrip_drive_open(o->ctx, o->device, &err))) {
        fprintf(stderr, _("madrip: %s\n"), err.message);
        return EXIT_FAILURE;
    }
    /* Its own settings: its max-read. */
    madrip_settings_drive_setup(o->rip_settings, *drive);
    return EXIT_SUCCESS;
}

/* Save @offset as @drive's own read offset, [drive.MODEL] offset, in the
 * configuration file, saying so; not with --no-config. */
static bool save_drive_offset(struct options *o, const madrip_drive_info *drive,
                              int32_t offset)
{
    char section[160], value[16];
    madrip_error err;
    if (o->no_config || !o->rip_settings ||
        !madrip_settings_drive_section(drive, section, sizeof(section)))
        return false;
    snprintf(value, sizeof(value), "%d", (int)offset);
    fflush(stdout); /* what was found, before what became of it */
    madrip_settings *saved =
        madrip_settings_save(o->rip_settings, section, "offset", value, &err);
    if (!saved) {
        fprintf(stderr, _("madrip: the read offset was not saved: %s\n"),
                err.message);
        return false;
    }
    /* The next rip's, with it; the first stay for what points into them. */
    if (o->rip_settings != o->first_settings)
        madrip_settings_free(o->rip_settings);
    o->rip_settings = saved;
    fprintf(stderr,
            _("madrip: read offset %+d saved for %s %s: %s.offset in "
              "%s\n"),
            (int)offset, drive->vendor, drive->model, section,
            madrip_settings_path(o->rip_settings, NULL));
    return true;
}

static int cmd_drives(const struct options *o)
{
    madrip_error err;
    char **devices = madrip_drive_list(o->ctx, &err);
    if (!devices) {
        fprintf(stderr, _("madrip: %s\n"), err.message);
        return EXIT_FAILURE;
    }
    if (!devices[0])
        fprintf(stderr, _("madrip: no CD drives found\n"));
    for (char **d = devices; *d; d++) {
        madrip_drive_info info;
        printf("%s", *d);
        madrip_drive *drive = madrip_drive_open(o->ctx, *d, NULL);
        if (drive) {
            char section[160];
            if (madrip_drive_get_info(drive, &info, NULL) == MADRIP_OK &&
                info.vendor[0]) {
                printf("\t%s %s %s", info.vendor, info.model, info.revision);
                /* Its own settings' section, and what it has saved. */
                if (madrip_settings_drive_section(&info, section,
                                                  sizeof(section))) {
                    printf("\t[%s]", section);
                    const char *keys[] = {"offset", "max-read"};
                    for (size_t k = 0; k < 2 && o->rip_settings; k++) {
                        const char *v = madrip_settings_get(
                            o->rip_settings, section, keys[k], NULL);
                        if (v)
                            printf(" %s %s", keys[k], v);
                    }
                }
            }
            madrip_drive_close(drive);
        }
        printf("\n");
    }
    madrip_drive_list_free(devices);
    return EXIT_SUCCESS;
}

static int cmd_formats(const struct options *o)
{
    const madrip_encoder_info *e;
    for (size_t i = 0; (e = madrip_encoder_get(o->ctx, i)); i++) {
        printf("%-6s %s%s%s\n", e->name, e->description,
               e->tags ? "" : _(" (no tags)"),
               e->available ? "" : _(" (not built)"));
        const char *line = e->options;
        while (line && *line) {
            const char *end = strchr(line, '\n');
            int n = end ? (int)(end - line) : (int)strlen(line);
            printf("         %.*s\n", n, line);
            line = end ? end + 1 : NULL;
        }
    }
    printf(_("\nMetadata providers:\n"));
    const madrip_provider_info *p;
    for (size_t i = 0; (p = madrip_provider_get(i)); i++) {
        printf("%-12s %s%s%s\n", p->name, p->description,
               p->network ? _(" (network)") : "",
               p->available ? "" : _(" (not built)"));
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
    madrip_toc_init(&toc);
    if (madrip_read_toc(drive, &toc, &err) != MADRIP_OK) {
        fprintf(stderr, _("madrip: %s\n"), err.message);
        madrip_drive_close(drive);
        return EXIT_FAILURE;
    }

    madrip_read_options ro;
    madrip_read_options_init(&ro);
    ro.max_retries = o->retries;
    if (madrip_read_pregaps(drive, &toc, &ro, &err) != MADRIP_OK)
        fprintf(stderr, _("madrip: %s\n"), err.message);

    madrip_drive_info info;
    printf("%s: %s", madrip_drive_is_image(drive) ? _("Image") : _("Drive"),
           madrip_drive_device(drive));
    if (madrip_drive_get_info(drive, &info, NULL) == MADRIP_OK &&
        info.vendor[0])
        printf(" (%s %s %s)", info.vendor, info.model, info.revision);
    printf("\n");
    if (toc.mcn[0])
        printf(_("MCN: %s\n"), toc.mcn);
    for (int i = 0; i < toc.track_count && toc.session_count > 1; i++)
        if (toc.tracks[i].session == toc.session_count) {
            printf(_("Sessions: %d, the last from track %d\n"),
                   toc.session_count, toc.tracks[i].number);
            break;
        }
    madrip_subchannel sub = madrip_drive_subchannel(drive);
    if (!madrip_drive_is_image(drive))
        printf(_("Q sub-channel: %s\n"),
               sub == MADRIP_SUBCHANNEL_RAW ? _("raw P-W")
               : sub == MADRIP_SUBCHANNEL_Q ? _("formatted Q")
                                            : _("not given, so no pregaps"));

    printf(_("\nTrack  Start   Length  Duration  Pregap    Type   Flags     "
             "ISRC\n"));
    for (int i = 0; i < toc.track_count; i++) {
        const madrip_track *t = &toc.tracks[i];
        printf("%5d  %6d  %6d  ", t->number, t->start, t->length);
        print_duration(t->length);
        if (t->pregap < 0) {
            printf("  %-8s", "?");
        } else {
            /* Track 1's with the two seconds before sector 0, as rip
             * logs have it (EAC's, XLD's...). */
            printf("  ");
            print_duration(t->start - t->pregap + (i == 0 ? 150 : 0));
        }
        printf("  %-5s  %-3s %-4s  %s\n", t->audio ? "audio" : "data",
               t->preemphasis ? "pre" : "-", t->copy_permitted ? "copy" : "-",
               t->isrc);
    }
    printf(_("Lead-out %6d          "), toc.leadout);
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

static bool cancel_lookup(void *opaque)
{
    (void)opaque;
    return interrupted != 0;
}

static void print_tags(const madrip_tags *tags, const char *indent)
{
    const char *k, *v;
    for (size_t i = 0; madrip_tags_at(tags, i, &k, &v); i++)
        printf("%s%s=%s\n", indent, k, v);
}

/* What a session's error means for the exit status. */
static int exit_status(madrip_status st)
{
    return st == MADRIP_ERR_CANCELLED ? 130
           : st == MADRIP_ERR_INVALID_ARGUMENT || st == MADRIP_ERR_UNSUPPORTED
               ? EXIT_USAGE
               : EXIT_FAILURE;
}

static bool rip_cancelled(void *opaque)
{
    (void)opaque;
    return interrupted != 0;
}

static void rip_message(void *opaque, const madrip_rip_message *m);

/* --search-artist, --search-title: MusicBrainz searched too, its
 * releases after the lookup's. */
static madrip_status search(const struct options *o, madrip_rip *rip,
                            madrip_error *err)
{
    if (!o->search_artist && !o->search_title)
        return MADRIP_OK;
    size_t found = 0;
    madrip_status st =
        madrip_rip_search(rip, o->search_artist, o->search_title, &found, err);
    if (st == MADRIP_OK && !o->quiet)
        fprintf(stderr,
                P_("madrip: the search found %lu release\n",
                   "madrip: the search found %lu releases\n", found),
                (unsigned long)found);
    return st;
}

static int cmd_lookup(struct options *o)
{
    madrip_error err;
    madrip_rip_options ro;
    madrip_status st = madrip_settings_rip_options(o->rip_settings, &ro, &err);
    if (st != MADRIP_OK) {
        fprintf(stderr, _("madrip: %s\n"), err.message);
        return EXIT_USAGE;
    }
    /* Nothing is written: no format to set up. */
    ro.formats = "pcm";
    ro.format_options = NULL;
    madrip_rip_callbacks cb;
    madrip_rip_callbacks_init(&cb);
    cb.callback_data = o;
    cb.cancel = rip_cancelled;
    cb.message = rip_message;
    madrip_disc_ids *ids = NULL;
    madrip_rip *rip = madrip_rip_new(o->ctx, &ro, &cb, &err);
    st = rip ? madrip_rip_open(rip, &err) : err.status;
    if (st == MADRIP_OK &&
        !(ids = madrip_disc_ids_compute(madrip_rip_toc(rip), &err)))
        st = err.status;
    if (st != MADRIP_OK) {
        fprintf(stderr, _("madrip: %s\n"), err.message);
        madrip_rip_free(rip);
        return exit_status(st) == EXIT_USAGE ? EXIT_USAGE : EXIT_FAILURE;
    }
    printf(_("MusicBrainz disc ID: %s\n"), ids->musicbrainz);
    printf(_("freedb disc ID:      %s\n"), ids->freedb);
    printf(_("AccurateRip IDs:     %03d-%08x-%08x-%08x\n"), ids->audio_tracks,
           ids->accuraterip_id1, ids->accuraterip_id2, ids->accuraterip_cddb);
    madrip_free(ids);

    /* The lookup's releases, then a search's. */
    size_t looked_up = 0;
    if ((st = madrip_rip_lookup(rip, &err)) == MADRIP_OK) {
        looked_up = madrip_rip_release_count(rip);
        st = search(o, rip, &err);
    }
    if (st != MADRIP_OK) {
        fprintf(stderr, _("madrip: %s\n"), err.message);
        madrip_rip_free(rip);
        return exit_status(st);
    }
    size_t total = madrip_rip_release_count(rip);
    printf(P_("\n%lu release found\n", "\n%lu releases found\n", total),
           (unsigned long)total);
    for (size_t i = 0; i < total; i++) {
        const madrip_release *r = madrip_rip_release_at(rip, i);
        printf("\n%lu. [%s, %s] %s\n", (unsigned long)i + 1,
               madrip_release_provider(r),
               i >= looked_up            ? _("search")
               : madrip_release_exact(r) ? _("disc ID")
                                         : _("close TOC"),
               madrip_release_description(r));
        if (o->verbose) {
            print_tags(madrip_release_album_tags(r), "    ");
            for (int n = 1; n <= MADRIP_MAX_TRACKS; n++) {
                const madrip_tags *t = madrip_release_track_tags(r, n);
                if (!t)
                    continue;
                printf(_("    track %d:\n"), n);
                print_tags(t, "      ");
            }
        } else {
            for (int n = 1; n <= MADRIP_MAX_TRACKS; n++) {
                const madrip_tags *t = madrip_release_track_tags(r, n);
                const char *title = madrip_tags_get(t, "TITLE");
                const char *artist = madrip_tags_get(t, "ARTIST");
                if (title)
                    printf("   %2d  %s%s%s\n", n, title, artist ? " / " : "",
                           artist ? artist : "");
            }
        }
    }
    if (madrip_rip_musicbrainz_url(rip))
        printf(_("\nMusicBrainz does not know this disc's ID. To add it to its "
                 "release there:\n  %s\n"),
               madrip_rip_musicbrainz_url(rip));
    madrip_rip_free(rip);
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

static void print_candidates(const madrip_offset_candidate *c, size_t n,
                             FILE *f)
{
    for (size_t i = 0; i < n; i++)
        fprintf(f,
                P_("  %+5d samples: %d track, confidence %d\n",
                   "  %+5d samples: %d tracks, confidence %d\n", c[i].tracks),
                c[i].offset, c[i].tracks, c[i].confidence);
}

static int cmd_offset(struct options *o)
{
    madrip_drive *drive;
    int ret = open_drive(o, &drive);
    if (ret != EXIT_SUCCESS)
        return ret;
    madrip_error err;
    madrip_drive_info info;
    madrip_toc toc;
    bool known = madrip_drive_get_info(drive, &info, &err) == MADRIP_OK &&
                 info.vendor[0];
    /* What --save saves: the disc's, if sure, else the list's. */
    bool listed = false, sure = false;
    int32_t listed_offset = 0, disc_offset = 0;
    madrip_fetch_options fo;
    madrip_fetch_options_init(&fo);
    fo.server = o->accuraterip_server;
    fo.cancel = cancel_lookup;
    if (known) {
        uint32_t submissions = 0;
        char section[160];
        printf(_("Drive: %s %s %s\n"), info.vendor, info.model, info.revision);
        if (madrip_settings_drive_section(&info, section, sizeof(section))) {
            const char *own = o->rip_settings
                                  ? madrip_settings_get(o->rip_settings,
                                                        section, "offset", NULL)
                                  : NULL;
            printf(_("Its own setting: %s.offset = %s\n"), section,
                   own ? own : "(none)");
        }
        if (madrip_offset_lookup(o->ctx, &info, &fo, &listed, &listed_offset,
                                 &submissions, &err) != MADRIP_OK)
            fprintf(stderr, _("madrip: %s\n"), err.message);
        else if (listed)
            printf(P_("AccurateRip's list: %+d samples (%u submission)\n",
                      "AccurateRip's list: %+d samples (%u submissions)\n",
                      submissions),
                   listed_offset, submissions);
        else
            printf(_("AccurateRip's list: not listed\n"));
    }

    madrip_accuraterip *db = NULL;
    madrip_toc_init(&toc);
    if (madrip_read_toc(drive, &toc, &err) != MADRIP_OK) {
        printf(_("No disc to find the offset from: %s\n"), err.message);
    } else if (!(db = madrip_accuraterip_fetch(o->ctx, &toc, &fo, &err))) {
        fprintf(stderr, _("madrip: %s\n"), err.message);
        ret = EXIT_FAILURE;
    } else if (!madrip_accuraterip_count(db)) {
        printf(_("AccurateRip does not know this disc: try another\n"));
    } else {
        madrip_offset_candidate c[8];
        size_t n = 0;
        madrip_read_options ro;
        madrip_read_options_init(&ro);
        ro.paranoia = o->paranoia;
        ro.max_retries = o->retries;
        if (madrip_offset_detect(drive, &toc, db, &ro, c, 8, &n, &err) !=
            MADRIP_OK) {
            fprintf(stderr, _("madrip: %s\n"), err.message);
            ret = EXIT_FAILURE;
        } else if (!n) {
            printf(_("From this disc: no offset within %d samples matches\n"),
                   MADRIP_MAX_OFFSET);
        } else {
            printf(P_("From this disc (%lu pressing in AccurateRip):\n",
                      "From this disc (%lu pressings in AccurateRip):\n",
                      madrip_accuraterip_count(db)),
                   (unsigned long)madrip_accuraterip_count(db));
            print_candidates(c, n, stdout);
            sure = c[0].tracks >= 2 && !(n > 1 && c[1].tracks == c[0].tracks);
            disc_offset = c[0].offset;
            if (n > 1)
                printf(_("Other pressings put the audio elsewhere on their "
                         "discs, so one disc\ncannot tell them from the "
                         "drive's offset: the likeliest comes first, and\n"
                         "another disc confirms it.\n"));
        }
    }
    madrip_accuraterip_free(db);
    madrip_drive_close(drive);
    if (o->offset_save) {
        if (!known) {
            fprintf(stderr, _("madrip: the drive does not say what it is: "
                              "nothing to save it under\n"));
            ret = EXIT_FAILURE;
        } else if (o->no_config) {
            fprintf(stderr, _("madrip: --save: --no-config leaves no "
                              "configuration file to save to\n"));
            ret = EXIT_USAGE;
        } else if (sure || listed) {
            if (!save_drive_offset(o, &info,
                                   sure ? disc_offset : listed_offset))
                ret = EXIT_FAILURE;
        } else {
            fprintf(stderr, _("madrip: no offset found for sure: nothing "
                              "saved (another disc AccurateRip knows may "
                              "tell)\n"));
            ret = ret == EXIT_SUCCESS ? EXIT_FAILURE : ret;
        }
    }
    return ret;
}

static void print_ctdb_result(bool checked, const madrip_ctdb_result *c)
{
    if (!checked)
        return;
    if (c->accurate && c->confidence_unshifted != c->confidence) {
        fprintf(stderr,
                _("          CTDB: accurate, confidence %d of %d (%d at this "
                  "offset"),
                c->confidence, c->total, c->confidence_unshifted);
        /* Where the others matched: the shift most did at, the rest. */
        int32_t at = 0;
        if (MADRIP_HAS_FIELD(c, shift_confidence) && c->shift_confidence) {
            at = c->shift_confidence;
            fprintf(stderr, _(", %d at %+d samples"), at, c->shift);
        }
        if (at && c->confidence_unshifted + at < c->confidence)
            fprintf(stderr, _(", %d at others"),
                    c->confidence - c->confidence_unshifted - at);
        fprintf(stderr, ")\n");
    } else if (c->accurate)
        fprintf(stderr, _("          CTDB: accurate, confidence %d of %d\n"),
                c->confidence, c->total);
    else if (c->in_database)
        fprintf(stderr, _("          CTDB: no match among %d rips\n"),
                c->total);
    else
        fprintf(stderr, _("          CTDB: not in the database\n"));
}

static const char *lowered(const char *s, char *out, size_t size);

static const char *method_title(madrip_verify_method m)
{
    return m == MADRIP_VERIFY_ACCURATERIP ? "AccurateRip" : _("the CTDB");
}

/* verify's and repair's progress, as a rip's: on a terminal only, and
 * redrawn as the percentage changes. */
struct files_report {
    bool show;
    int last_percent;
};

static void verify_progress(void *opaque, int64_t done, int64_t total)
{
    struct files_report *p = opaque;
    if (p->show && total) {
        int percent = (int)(done * 100 / total);
        if (percent != p->last_percent) {
            fputc('\r', stderr);
            fprintf(stderr, _("Reading the files: %3d%%"), percent);
            p->last_percent = percent;
        }
    }
}

static bool verify_cancel(void *opaque)
{
    (void)opaque;
    return interrupted != 0;
}

static void print_db(const char *name, madrip_db_state s, const char *problem,
                     bool offline)
{
    if (s == MADRIP_DB_UNREACHABLE && offline) {
        fprintf(stderr, _("%-13snot asked: offline\n"), name);
        return;
    }
    fprintf(stderr, "%-13s%s%s\n", name,
            s == MADRIP_DB_NOT_ASKED     ? _("not asked")
            : s == MADRIP_DB_UNREACHABLE ? _("could not be asked: ")
            : s == MADRIP_DB_UNKNOWN     ? _("does not know the disc")
                                         : _("knows the disc"),
            s == MADRIP_DB_UNREACHABLE ? problem : "");
}

/* madrip verify CUE: the files' tracks against the databases, and the
 * log's CRC32s. */
/* Where madrip verify's or repair's TOC came from: the log, or the cue
 * sheet, where only madrip's own says which data tracks it leaves out. */
/* Files taken by their track numbers: said, as it is a guess. */
static void print_renamed(int files)
{
    if (files)
        fprintf(stderr,
                P_("Files:       %d not there by the cue sheet's name: taken "
                   "by its track number\n",
                   "Files:       %d not there by the cue sheet's names: taken "
                   "by their track numbers\n",
                   files),
                files);
}

static void print_toc_source(const madrip_toc *toc, bool from_log,
                             const char *log_path, bool foreign)
{
    if (from_log) {
        fprintf(stderr, _("TOC:         from the log, %s\n"), log_path);
        return;
    }
    bool data = false;
    for (int i = 0; i < toc->track_count; i++)
        data |= !toc->tracks[i].audio;
    fprintf(stderr, _("TOC:         from the cue sheet%s%s\n"),
            log_path  ? _(" (the log has none)")
            : foreign ? _(" (the log beside it is another ripper's, left out)")
                      : _(", without a log"),
            data ? "" : _(": an audio-only disc is assumed"));
}

static int cmd_verify(struct options *o)
{
    if (!o->verify_cue) {
        fprintf(stderr, _("madrip: verify takes the rip's cue sheet\n"));
        return EXIT_USAGE;
    }
    madrip_verify_options fo;
    madrip_verify_options_init(&fo);
    fo.cue = o->verify_cue;
    fo.accuraterip_server = o->accuraterip_server;
    fo.ctdb_server = o->ctdb_server && *o->ctdb_server ? o->ctdb_server : NULL;
    if (fo.accuraterip_server && !*fo.accuraterip_server)
        fo.accuraterip_server = NULL;
    fo.cancel = verify_cancel;
    struct files_report report = {!o->quiet && isatty(fileno(stderr)), -1};
    fo.progress = verify_progress;
    fo.progress_data = &report;
    madrip_error err;

    /* The methods: --verify's, or the setting's, but reading again,
     * which needs the disc. */
    const char *list = o->verify ? o->verify : o->verify_methods;
    if (list) {
        char word[64];
        madrip_verify_method m[MADRIP_VERIFY_MAX];
        size_t count;
        if (madrip_verify_parse(lowered(list, word, sizeof(word)), m,
                                MADRIP_VERIFY_MAX, &count, &err) != MADRIP_OK) {
            fprintf(stderr, _("madrip: --verify: %s\n"), err.message);
            return EXIT_USAGE;
        }
        fo.verify_count = count;
        for (size_t i = 0; i < count; i++)
            fo.verify[i] = m[i];
    }

    fo.log = o->verify_log;

    madrip_verify_report *r = madrip_verify_files(o->ctx, &fo, &err);
    if (report.show)
        fprintf(stderr, "\r%-30s\r", "");
    if (!r) {
        fprintf(stderr, _("madrip: %s\n"), err.message);
        return err.status == MADRIP_ERR_CANCELLED ? 130 : EXIT_FAILURE;
    }
    print_toc_source(r->toc, r->toc_from_log, r->log_path, r->log_foreign);
    print_renamed(r->files_renamed);
    bool changed_log =
        r->log_path && r->log_check == MADRIP_RIP_LOG_CHECK_CHANGED;
    if (changed_log)
        fprintf(stderr, _("Log:         changed since the rip: its checksum "
                          "is not the rest's, so what it says may not be the "
                          "rip's\n"));
    bool offline = false;
    madrip_settings_get_bool(o->rip_settings, "network", "offline", &offline);
    print_db("AccurateRip:", r->accuraterip, r->accuraterip_problem.message,
             offline);
    print_db("CTDB:", r->ctdb, r->ctdb_problem.message, offline);
    for (size_t i = 0; i < r->count; i++) {
        const madrip_verify_track *t = madrip_verify_track_at(r, i);
        fprintf(stderr, _("Track %02d: %s\n          CRC32 %08X"), t->number,
                shown(t->path), t->sums.crc32);
        if (t->in_log && !t->deemphasized)
            fprintf(stderr,
                    t->log_matches ? _(", as the log's\n")
                                   : _(", NOT the log's %08X: the "
                                       "file has changed\n"),
                    t->log_crc32);
        else
            fprintf(stderr, "\n");
        if (t->deemphasized) {
            fprintf(stderr, _("          De-emphasised when written: not the "
                              "disc's audio, so not checked\n"));
            continue;
        }
        if (t->ar_checked) {
            if (t->ar->accurate)
                fprintf(stderr,
                        _("          AccurateRip: accurate, confidence "
                          "%d (v2) + %d (v1) of %d\n"),
                        t->ar->confidence_v2, t->ar->confidence_v1,
                        t->ar->total);
            else if (t->ar->silent)
                fprintf(stderr, _("          AccurateRip: digital silence, "
                                  "which it does not check\n"));
            else if (t->ar->in_database)
                fprintf(stderr,
                        _("          AccurateRip: no match among %d "
                          "rips\n"),
                        t->ar->total);
            else
                fprintf(stderr, _("          AccurateRip: not in the "
                                  "database\n"));
        }
        print_ctdb_result(t->ctdb_checked, t->ctdb);
        if (t->verified && t->shifted)
            fprintf(stderr,
                    _("          Verified by %s, by another "
                      "pressing's rips (%d of %d), %+d samples "
                      "apart\n"),
                    method_title(t->verified_by), t->shift_confidence,
                    t->shift_total, t->shift);
        else if (t->verified)
            fprintf(stderr, _("          Verified by %s\n"),
                    method_title(t->verified_by));
        else
            fprintf(stderr, _("          Not verified\n"));
    }
    for (size_t i = 0; i < r->data_count; i++) {
        const madrip_verify_data_track *d = madrip_verify_data_track_at(r, i);
        fprintf(stderr, _("Track %02d: data%s, %s: %s\n"), d->number,
                d->mode == 1   ? _(", Mode 1")
                : d->mode == 2 ? _(", Mode 2")
                               : "",
                d->extracted ? _("kept as its files")
                : d->raw     ? "raw"
                             : _("its user data (an ISO)"),
                shown(d->path));
        if (d->extracted) {
            fprintf(stderr, _("          Its files are not checked\n"));
            continue;
        }
        if (!d->found) {
            fprintf(stderr, _("          NOT there\n"));
            continue;
        }
        if (d->raw && !d->whole)
            fprintf(stderr, _("          NOT whole sectors: cut short\n"));
        if (d->raw && d->edc_errors)
            fprintf(stderr,
                    P_("          EDC: %d of %d sector NOT as its EDC says\n",
                       "          EDC: %d of %d sectors NOT as their EDC "
                       "says\n",
                       d->edc_checked),
                    d->edc_errors, d->edc_checked);
        else if (d->raw)
            fprintf(stderr,
                    P_("          EDC: %d sector, as its EDC says\n",
                       "          EDC: %d sectors, each as its EDC says\n",
                       d->edc_checked),
                    d->edc_checked);
        fprintf(stderr, _("          CRC32 %08X"), d->crc32);
        if (d->in_log)
            fprintf(stderr,
                    d->log_matches ? _(", as the log's\n")
                                   : _(", NOT the log's %08X: the "
                                       "file has changed\n"),
                    d->log_crc32);
        else
            fprintf(stderr, "\n");
    }
    int checkable = (int)r->count - r->deemphasized;
    if (fo.verify_count) {
        fprintf(stderr,
                P_("Verified: %d of %d track", "Verified: %d of %d tracks",
                   checkable),
                r->verified, checkable);
        if (r->deemphasized)
            fprintf(stderr, _(" (%d de-emphasised, not checked)"),
                    r->deemphasized);
        fprintf(stderr, "\n");
    }
    if (r->log_mismatches)
        fprintf(stderr,
                P_("%d track's CRC32 is not the log's\n",
                   "%d tracks' CRC32s are not the log's\n", r->log_mismatches),
                r->log_mismatches);
    if (r->data_problems)
        fprintf(stderr,
                P_("%d data track not as it was ripped\n",
                   "%d data tracks not as they were ripped\n",
                   r->data_problems),
                r->data_problems);
    int code = (!fo.verify_count || r->verified == checkable) &&
                       !r->log_mismatches && !r->data_problems && !changed_log
                   ? EXIT_SUCCESS
                   : EXIT_INEXACT;
    madrip_verify_report_free(r);
    return code;
}

/* madrip repair CUE -o DIR: the rip, repaired from the CTDB's parity
 * data, into DIR. */
static int cmd_repair(struct options *o)
{
    if (!o->repair_cue) {
        fprintf(stderr, _("madrip: repair takes the rip's cue sheet\n"));
        return EXIT_USAGE;
    }
    if (!o->output_given || !o->output || !*o->output) {
        fprintf(stderr, _("madrip: repair writes the repaired rip into a "
                          "directory of its own: give it with -o DIR\n"));
        return EXIT_USAGE;
    }
    madrip_repair_options ro;
    madrip_repair_options_init(&ro);
    ro.cue = o->repair_cue;
    ro.log = o->verify_log;
    ro.out_dir = o->output;
    ro.ctdb_server = o->ctdb_server && *o->ctdb_server ? o->ctdb_server : NULL;
    ro.ctdb_parity_server = o->ctdb_parity_server;
    ro.cancel = verify_cancel;
    struct files_report report = {!o->quiet && isatty(fileno(stderr)), -1};
    ro.progress = verify_progress;
    ro.progress_data = &report;
    madrip_error err;
    madrip_repair_report *r = madrip_repair_files(o->ctx, &ro, &err);
    if (report.show)
        fprintf(stderr, "\r%-30s\r", "");
    if (!r) {
        fprintf(stderr, _("madrip: %s\n"), err.message);
        return err.status == MADRIP_ERR_CANCELLED ? 130 : EXIT_FAILURE;
    }
    print_toc_source(r->toc, r->toc_from_log, r->log_path, r->log_foreign);
    print_renamed(r->files_renamed);
    char offset[64] = "", conf[96];
    if (r->offset)
        snprintf(offset, sizeof(offset), _(", its audio %+d samples apart"),
                 r->offset);
    if (r->other_toc)
        snprintf(conf, sizeof(conf),
                 _("confidence %d, an entry of another TOC with this audio"),
                 r->confidence);
    else
        snprintf(conf, sizeof(conf), _("confidence %d of %d"), r->confidence,
                 r->total);
    int code = EXIT_SUCCESS;
    switch (r->outcome) {
    case MADRIP_REPAIR_NOT_NEEDED:
        fprintf(stderr,
                _("Nothing to repair: the rip is CTDB entry %" PRIu32 "'s "
                  "(%s)%s\n"),
                r->entry_id, conf, offset);
        break;
    case MADRIP_REPAIR_DONE:
        fprintf(stderr,
                _("Repaired from CTDB entry %" PRIu32 " (%s, %d syndromes a "
                  "column)%s: %" PRId64 " words changed\n"),
                r->entry_id, conf, r->npar, offset, r->words_fixed);
        for (size_t i = 0; i < r->track_count; i++) {
            const madrip_repair_track *t = madrip_repair_track_at(r, i);
            if (t->samples_fixed)
                fprintf(stderr, _("Track %02d: %" PRId64 " samples repaired\n"),
                        t->number, t->samples_fixed);
        }
        fprintf(stderr, _("Written:\n"));
        for (size_t i = 0; i < r->written_count; i++)
            fprintf(stderr, "  %s\n", shown(r->written[i]));
        break;
    case MADRIP_REPAIR_UNKNOWN:
    case MADRIP_REPAIR_NO_PARITY:
    case MADRIP_REPAIR_NOT_REPAIRABLE:
        fprintf(stderr, _("Cannot repair: %s\n"), r->why.message);
        code = EXIT_CANNOT;
        break;
    case MADRIP_REPAIR_FAILED:
        fprintf(stderr, _("Cannot repair: %s\n"), r->why.message);
        code = EXIT_INEXACT;
        break;
    }
    madrip_repair_report_free(r);
    return code;
}

#ifdef _WIN32
/* UTF-8 of a wide string, malloc'd; NULL if it cannot be. */
static char *utf8_of(const wchar_t *w)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    char *s = n > 0 ? malloc((size_t)n) : NULL;
    if (s && WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL) != n) {
        free(s);
        s = NULL;
    }
    return s;
}

/* fopen() for a UTF-8 path: Windows' fopen() takes the ANSI code page. */
static FILE *utf8_fopen(const char *path, const char *mode)
{
    wchar_t wpath[MAX_PATH * 2], wmode[8];
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wpath,
                             MAX_PATH * 2) ||
        !MultiByteToWideChar(CP_UTF8, 0, mode, -1, wmode, 8))
        return NULL;
    return _wfopen(wpath, wmode);
}
#define fopen utf8_fopen

static UINT console_cp;

static void restore_console(void)
{
    SetConsoleOutputCP(console_cp);
}

/* madrip's strings are UTF-8, so its arguments are taken as UTF-8 from
 * the wide command line (argv is in the ANSI code page), and the console
 * shows what it prints as UTF-8, as it was set back at exit.  The strings
 * are kept until the process ends. */
static char **utf8_argv(int *argc, char **argv)
{
    console_cp = GetConsoleOutputCP();
    if (console_cp && console_cp != CP_UTF8 && SetConsoleOutputCP(CP_UTF8))
        atexit(restore_console);
    int n = 0;
    wchar_t **w = CommandLineToArgvW(GetCommandLineW(), &n);
    char **v = w && n > 0 ? calloc((size_t)n + 1, sizeof(*v)) : NULL;
    for (int i = 0; v && i < n; i++)
        if (!(v[i] = utf8_of(w[i]))) {
            while (i--)
                free(v[i]);
            free(v);
            v = NULL;
        }
    if (w)
        LocalFree(w);
    if (!v)
        return argv; /* as it is, then */
    *argc = n;
    return v;
}
#endif

static int cmd_check_log(int argc, char **argv, int first)
{
    if (first >= argc) {
        fprintf(stderr, _("madrip: check-log takes the logs to check\n"));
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
            fprintf(stderr, _("madrip: %s: %s\n"), argv[i], strerror(errno));
            ret = EXIT_FAILURE;
            continue;
        }
        fclose(f);
        madrip_rip_log_check result;
        madrip_error err;
        if (madrip_rip_log_verify(data, size, &result, &err) != MADRIP_OK) {
            fprintf(stderr, _("madrip: %s: %s\n"), argv[i], err.message);
            ret = EXIT_FAILURE;
        } else if (result == MADRIP_RIP_LOG_CHECK_OK) {
            printf(_("%s: checksum matches\n"), argv[i]);
        } else {
            printf("%s: %s\n", argv[i],
                   result == MADRIP_RIP_LOG_CHECK_CHANGED
                       ? _("CHANGED: the checksum does not match")
                       : _("no madrip checksum"));
            ret = EXIT_INEXACT;
        }
        free(data);
    }
    return ret;
}

/* Rip one track; EXIT_INEXACT if paranoia skipped sectors. */
/* --------------------------------------------------------------------- */
/* A rip, as the session tells it                                         */

struct report {
    const struct options *o;
    bool show;        /* the progress, on a terminal */
    int width; /* of the progress line shown, to clear */
};

/* "1:07", or "1:02:07". */
static void clock_text(char *buf, size_t size, int64_t ms)
{
    int64_t s = ms / 1000;
    if (s >= 3600)
        snprintf(buf, size, "%d:%02d:%02d", (int)(s / 3600), (int)(s / 60 % 60),
                 (int)(s % 60));
    else
        snprintf(buf, size, "%d:%02d", (int)(s / 60), (int)(s % 60));
}

/* The progress line gone, for what is printed next. */
static void clear_progress(struct report *p)
{
    if (p->width)
        fprintf(stderr, "\r%*s\r", p->width, "");
    p->width = 0;
}

/* How the rip goes, on one line redrawn: its track, what it does and how
 * fast, the whole rip's share and time left, and what the track's reads
 * met so far. */
static void rip_status(void *opaque, const madrip_rip_status *s)
{
    struct report *p = opaque;
    if (!p->show)
        return;
    char what[32];
    switch (s->phase) {
    case MADRIP_RIP_REREADING:
        snprintf(what, sizeof(what), "%s %d",
                 s->paranoia ? "paranoia" : _("re-read"), s->round);
        break;
    case MADRIP_RIP_WRITING:
        snprintf(what, sizeof(what), _("writing"));
        break;
    case MADRIP_RIP_REPAIRING:
        snprintf(what, sizeof(what), _("repairing"));
        break;
    default:
        snprintf(what, sizeof(what), "%s",
                 s->paranoia ? "paranoia" : _("reading"));
        break;
    }
    char line[256];
    int n;
    if (s->phase == MADRIP_RIP_REPAIRING)
        n = snprintf(line, sizeof(line), _("Repairing"));
    else
        n = snprintf(
            line, sizeof(line), _("Track %02d %-10s %3d%%"), s->track, what,
            s->track_total ? (int)(s->track_done * 100 / s->track_total) : 0);
    if (s->speed > 0)
        n += snprintf(line + n, sizeof(line) - (size_t)n, " %5.1fx", s->speed);
    char elapsed[16];
    clock_text(elapsed, sizeof(elapsed), s->elapsed_ms);
    n += snprintf(
        line + n, sizeof(line) - (size_t)n, _(" | rip %3d%% %s"),
        s->sectors_total ? (int)(s->sectors_done * 100 / s->sectors_total) : 0,
        elapsed);
    /* Time left, once there is enough to go on. */
    if (s->sectors_done * 20 >= s->sectors_total && s->elapsed_ms > 5000 &&
        s->sectors_done < s->sectors_total) {
        char left[16];
        clock_text(left, sizeof(left),
                   s->elapsed_ms * (s->sectors_total - s->sectors_done) /
                       s->sectors_done);
        n += snprintf(line + n, sizeof(line) - (size_t)n, _(", %s left"), left);
    }
    struct {
        const char *name;
        int32_t count;
    } met[] = {
        {"C2", s->c2_sectors},          {"differed", s->sectors_differed},
        {"re-read", s->sectors_reread}, {"errors", s->read_errors},
        {"fixed", s->fixups},           {"skipped", s->skips}};
    bool any = false;
    for (size_t i = 0; i < sizeof(met) / sizeof(met[0]); i++) {
        if (!met[i].count)
            continue;
        n += snprintf(line + n, sizeof(line) - (size_t)n, "%s%s %d",
                      any ? ", " : " | ", met[i].name, (int)met[i].count);
        any = true;
    }
    if (n >= (int)sizeof(line))
        n = (int)sizeof(line) - 1;
    /* Over the last, which may have been longer. */
    fprintf(stderr, "\r%s%*s", line, p->width > n ? p->width - n : 0, "");
    p->width = n;
}

/* For cmd_lookup the opaque is the options; for a rip, its report. */
static void rip_message(void *opaque, const madrip_rip_message *m)
{
    (void)opaque;
    if (m->level < MADRIP_LOG_WARNING && log_quiet)
        return;
    fprintf(stderr, _("madrip: %s\n"), m->text);
}

/* A rip's: under its progress line, which is redrawn after. */
static void rip_run_message(void *opaque, const madrip_rip_message *m)
{
    struct report *p = opaque;
    if (m->level < MADRIP_LOG_WARNING && log_quiet)
        return;
    if (p->show)
        clear_progress(p);
    rip_message(NULL, m);
}

/* "; 40 of digital silence, ...", for the AccurateRip summary. */
static const char *silence_note(int silent)
{
    static char note[96];
    if (!silent)
        return "";
    snprintf(note, sizeof(note),
             _("; %d of digital silence, which "
               "AccurateRip does not check"),
             silent);
    return note;
}

static void rip_track_done(void *opaque, const madrip_rip_track *t)
{
    struct report *p = opaque;
    const struct options *o = p->o;
    if (p->show)
        clear_progress(p);
    if (o->quiet)
        return;
    char *report = madrip_app_report_track(t, o->replaygain && !o->test);
    if (report)
        fputs(report, stderr);
    madrip_app_free(report);
}

/* -O must name a format that is written: it would do nothing else. */
static bool check_format_options(const struct options *o, const char *formats)
{
    for (int i = 0; i < o->setting_count; i++) {
        const char *s = o->settings[i];
        size_t fn = strcspn(s, ":");
        bool written = false;
        for (const char *p = formats; *p && !written;) {
            size_t n = strcspn(p, ",");
            written = n == fn && strncmp(p, s, fn) == 0;
            p += n + (p[n] == ',');
        }
        if (!written) {
            fprintf(stderr,
                    _("madrip: -O %s: %.*s is not among the formats "
                      "written\n"),
                    s, (int)fn, s);
            return false;
        }
    }
    return true;
}

/* --track-tag N:KEY=VALUE: one track's tags over everything; "" takes
 * a tag out. */
static int set_track_tags(const struct options *o, madrip_rip *rip)
{
    madrip_tags *by_track[MADRIP_MAX_TRACKS + 1] = {NULL};
    int ret = EXIT_SUCCESS;
    for (int i = 0; i < o->track_tag_count && ret == EXIT_SUCCESS; i++) {
        const char *s = o->track_tags[i];
        char *end;
        long n = strtol(s, &end, 10);
        const char *eq = *end == ':' ? strchr(end + 1, '=') : NULL;
        char key[128];
        size_t kl = eq ? (size_t)(eq - end - 1) : 0;
        if (end == s || n < 0 || n > MADRIP_MAX_TRACKS || !eq || !kl ||
            kl >= sizeof(key)) {
            fprintf(stderr,
                    _("madrip: --track-tag takes N:KEY=VALUE, not "
                      "\"%s\"\n"),
                    s);
            ret = EXIT_USAGE;
            break;
        }
        memcpy(key, end + 1, kl);
        key[kl] = '\0';
        if (!by_track[n] && !(by_track[n] = madrip_tags_new(NULL))) {
            ret = EXIT_FAILURE;
            break;
        }
        madrip_error e;
        if (madrip_tags_add(by_track[n], key, eq + 1, &e) != MADRIP_OK) {
            fprintf(stderr, _("madrip: --track-tag %s: %s\n"), s, e.message);
            ret = e.status == MADRIP_ERR_NO_MEMORY ? EXIT_FAILURE : EXIT_USAGE;
        }
    }
    madrip_error err;
    for (int n = 0; n <= MADRIP_MAX_TRACKS; n++) {
        if (ret == EXIT_SUCCESS && by_track[n] &&
            madrip_rip_set_track_tags(rip, n, by_track[n], &err) != MADRIP_OK) {
            fprintf(stderr, _("madrip: %s\n"), err.message);
            ret = EXIT_USAGE;
        }
        madrip_tags_free(by_track[n]);
    }
    return ret;
}

/* Rip the disc in @device, or in the settings' drive if NULL. */
/* A line from standard input into @line; false at its end, or on Ctrl-C
 * (which a read would not see, a signal() restarting it). */
static bool read_line(char *line, int size)
{
#ifndef _WIN32
    for (;;) {
        if (interrupted)
            return false;
        struct pollfd p = {STDIN_FILENO, POLLIN, 0};
        int n = poll(&p, 1, 250);
        if (n > 0)
            break;
        if (n < 0 && errno != EINTR)
            return false;
    }
#endif
    return fgets(line, size, stdin) && !interrupted;
}

/* madrip rip and watch --rip, without --release: the releases found,
 * more than one or one not the disc's for sure, listed and which to tag
 * with asked, where standard input and error are a terminal (else the
 * disc ID's, if one is).  MADRIP_ERR_CANCELLED on Ctrl-C or the input's
 * end. */
static madrip_status ask_release(madrip_rip *rip, madrip_error *err)
{
    size_t total = madrip_rip_release_count(rip);
    const madrip_release *chosen = madrip_rip_chosen(rip);
    /* A terminal to ask at, and to say it on. */
    if (total == 0 || (total == 1 && chosen) || !isatty(fileno(stdin)) ||
        !isatty(fileno(stderr)))
        return MADRIP_OK;
    size_t given = 0; /* 0: none */
    fprintf(stderr, "\n");
    for (size_t i = 0; i < total; i++) {
        const madrip_release *r = madrip_rip_release_at(rip, i);
        if (r == chosen)
            given = i + 1;
        fprintf(stderr, "%2lu. [%s, %s] %s\n", (unsigned long)i + 1,
                madrip_release_provider(r),
                madrip_release_exact(r) ? _("disc ID") : _("close TOC"),
                madrip_release_description(r));
    }
    for (;;) {
        fprintf(stderr,
                _("Which release tags it (1-%lu, 0 for none; Enter: "
                  "%lu)? "),
                (unsigned long)total, (unsigned long)given);
        fflush(stderr);
        char line[64];
        if (!read_line(line, sizeof(line))) {
            fprintf(stderr, "\n");
            err->status = MADRIP_ERR_CANCELLED;
            snprintf(err->message, sizeof(err->message),
                     _("no release chosen"));
            return err->status;
        }
        char *end;
        unsigned long typed = strtoul(line, &end, 10);
        while (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n')
            end++;
        size_t n = given;
        if (line[0] != '\n' && line[0] != '\r') {
            if (*end || end == line || typed > total)
                continue;
            n = (size_t)typed;
        }
        return madrip_rip_choose(rip, n ? n - 1 : SIZE_MAX, err);
    }
}

/* [output] after, --after: its command, run after the rip, which says
 * what it made in the command's environment.  Its failing does not
 * change the rip's exit status: it is said. */
static void run_after(const struct options *o, const madrip_rip *rip)
{
    if (!o->after || !*o->after)
        return;
    madrip_error err;
    char **env = madrip_app_after_environment(rip, &err);
    if (!env) {
        fprintf(stderr, _("madrip: --after: %s\n"), err.message);
        return;
    }
    if (!o->quiet)
        fprintf(stderr, _("madrip: running %s\n"), o->after);
    fflush(stdout);
    fflush(stderr);
    int status;
    madrip_status st = madrip_app_after_run(o->after, env, &status, &err);
    madrip_app_after_environment_free(env);
    if (st != MADRIP_OK)
        fprintf(stderr, _("madrip: --after: %s\n"), err.message);
    else if (status)
        fprintf(stderr, _("madrip: %s exited with %d\n"), o->after, status);
}

static int rip_disc(struct options *o, const char *device)
{
    madrip_error err;
    madrip_rip_options ro;
    madrip_status st = madrip_settings_rip_options(o->rip_settings, &ro, &err);
    if (st != MADRIP_OK) {
        fprintf(stderr, _("madrip: %s\n"), err.message);
        return EXIT_USAGE;
    }
    if (device)
        ro.device = device;
    if (o->test) {
        /* Nothing is written: no format to set up. */
        ro.test = true;
        ro.formats = "pcm";
        ro.format_options = NULL;
    } else if (!check_format_options(o, ro.formats)) {
        return EXIT_USAGE;
    }

    struct report report = {o, !o->quiet && isatty(fileno(stderr)), 0};
    madrip_rip_callbacks cb;
    madrip_rip_callbacks_init(&cb);
    cb.callback_data = &report;
    cb.status = rip_status;
    cb.cancel = rip_cancelled;
    cb.message = rip_run_message;
    cb.track_done = rip_track_done;
    madrip_rip *rip = madrip_rip_new(o->ctx, &ro, &cb, &err);
    st = rip ? madrip_rip_open(rip, &err) : err.status;
    if (st != MADRIP_OK) {
        fprintf(stderr, _("madrip: %s\n"), err.message);
        madrip_rip_free(rip);
        return exit_status(st);
    }

    /* -t, checked before the lookup makes anyone wait. */
    bool selected[MADRIP_MAX_TRACKS + 1] = {false};
    int tracks[MADRIP_MAX_TRACKS];
    size_t track_count = 0;
    if (o->tracks) {
        const madrip_toc *toc = madrip_rip_toc(rip);
        if (!parse_tracks(o->tracks, selected)) {
            fprintf(stderr, _("madrip: bad track list \"%s\"\n"), o->tracks);
            madrip_rip_free(rip);
            return EXIT_USAGE;
        }
        for (int n = 1; n <= MADRIP_MAX_TRACKS; n++) {
            const madrip_track *t = madrip_toc_track(toc, n);
            if (selected[n] &&
                (!t || (!t->audio && ro.data_tracks == MADRIP_DATA_NONE))) {
                fprintf(stderr, _("madrip: track %d is %s\n"), n,
                        t ? _("a data track: --data-tracks raw, iso or "
                              "directory keeps it")
                          : _("not on the disc"));
                madrip_rip_free(rip);
                return EXIT_USAGE;
            }
            if (selected[n])
                tracks[track_count++] = n;
        }
    }

    st = madrip_rip_lookup(rip, &err);
    if (st == MADRIP_OK)
        st = search(o, rip, &err);
    /* Which release, asked at a terminal unless --release says. */
    if (st == MADRIP_OK && o->release <= 0)
        st = ask_release(rip, &err);
    if (st == MADRIP_OK && o->track_tag_count) {
        int ret = set_track_tags(o, rip);
        if (ret != EXIT_SUCCESS) {
            madrip_rip_free(rip);
            return ret;
        }
    }
    if (st == MADRIP_OK && o->release > 0)
        st = madrip_rip_choose(rip, (size_t)o->release - 1, &err);
    else if (st == MADRIP_OK && madrip_rip_release_count(rip) &&
             !madrip_rip_chosen(rip) && !o->quiet)
        fprintf(stderr, _("madrip: madrip lookup lists them, --release N "
                          "picks one\n"));
    const madrip_release *release = madrip_rip_chosen(rip);
    if (st == MADRIP_OK && release && !o->quiet)
        fprintf(stderr, _("Release: %s [%s]\n"),
                madrip_release_description(release),
                madrip_release_provider(release));

#ifdef _WIN32
    if (st == MADRIP_OK && ro.directory && strcmp(ro.directory, "-") == 0)
        _setmode(_fileno(stdout), _O_BINARY);
#endif
    if (st == MADRIP_OK)
        st =
            madrip_rip_run(rip, track_count ? tracks : NULL, track_count, &err);
    if (report.show)
        clear_progress(&report);
    /* An offset found from this disc, the drive not in AccurateRip's
     * list: kept for it, for discs AccurateRip does not know. */
    const madrip_rip_summary *found = madrip_rip_summary_get(rip);
    int32_t found_offset = found ? found->offset : 0;
    madrip_drive_info found_drive;
    bool keep = found && found->offset_from == MADRIP_RIP_OFFSET_FROM_DISC &&
                madrip_drive_get_info(madrip_rip_drive(rip), &found_drive,
                                      NULL) == MADRIP_OK;
    if (st == MADRIP_ERR_EXISTS)
        fprintf(stderr,
                _("madrip: %s; --resume keeps the tracks the databases "
                  "vouch for and rips the rest, --overwrite writes "
                  "over them\n"),
                err.message);
    else if (st != MADRIP_OK)
        fprintf(stderr, _("madrip: %s\n"), err.message);
    /* Saved once the rip, which points into the settings, is gone. */
    if (st != MADRIP_OK) {
        madrip_rip_free(rip);
        if (keep)
            save_drive_offset(o, &found_drive, found_offset);
        return exit_status(st);
    }

    const madrip_rip_summary *sum = madrip_rip_summary_get(rip);
    if (!o->quiet && sum->album_gain && sum->album.valid)
        fprintf(stderr,
                _("Album: ReplayGain %+.2f dB, peak %.6f (true peak "
                  "%.6f), %.2f LUFS\n"),
                sum->album.gain, sum->album.peak, sum->album.true_peak,
                sum->album.loudness);
    if (!o->quiet && (sum->checked || sum->silent)) {
        int shifted = sum->accurate_shifted;
        fprintf(stderr,
                P_("AccurateRip: %d of %d track accurate",
                   "AccurateRip: %d of %d tracks accurate", sum->checked),
                sum->accurate + shifted, sum->checked);
        /* Those matched shifted: where. */
        if (shifted && sum->accurate)
            fprintf(stderr, _(": %d at this offset, %d at "), sum->accurate,
                    shifted);
        else if (shifted)
            fprintf(stderr, _(", at "));
        if (shifted && sum->accurate_shift)
            fprintf(stderr, _("%+d samples"), sum->accurate_shift);
        else if (shifted)
            fprintf(stderr, _("other offsets"));
        fprintf(stderr, "%s\n", silence_note(sum->silent));
    }
    if (!o->quiet && sum->ctdb_checked)
        fprintf(stderr,
                P_("CTDB: %d of %d track accurate\n",
                   "CTDB: %d of %d tracks accurate\n", sum->ctdb_checked),
                sum->ctdb_accurate, sum->ctdb_checked);
    if (!o->quiet && sum->verified + sum->unverified)
        fprintf(stderr,
                P_("Verified: %d of %d track%s\n",
                   "Verified: %d of %d tracks%s\n",
                   sum->verified + sum->unverified),
                sum->verified, sum->verified + sum->unverified,
                sum->contradicted ? _("; a database contradicts some") : "");
    if (!o->quiet && sum->repaired)
        fprintf(stderr,
                P_("Repaired: %d track from the CTDB's parity data\n",
                   "Repaired: %d tracks from the CTDB's parity data\n",
                   sum->repaired),
                sum->repaired);
    if (o->test)
        fprintf(stderr,
                P_("Test: %d of %d track read exactly; nothing was written\n",
                   "Test: %d of %d tracks read exactly; nothing was "
                   "written\n",
                   sum->tracks),
                sum->exact, sum->tracks);
    else
        run_after(o, rip);
    bool ok = sum->ok; /* the session's, gone with it */
    madrip_rip_free(rip);
    if (keep)
        save_drive_offset(o, &found_drive, found_offset);
    return ok ? EXIT_SUCCESS : EXIT_INEXACT;
}

/* A rip writes its files where -o or output.directory says, which has no
 * default; a test writes none.  Says so, and false, if neither is. */
static bool have_output(const struct options *o)
{
    if (o->test || (o->output && *o->output))
        return true;
    fprintf(stderr, _("madrip: no output directory: give one with -o DIR, or "
                      "set it once with\n  madrip config set output.directory "
                      "DIR\n"));
    return false;
}

static int cmd_rip(struct options *o)
{
    if (!have_output(o))
        return EXIT_USAGE;
    return rip_disc(o, NULL);
}

/* --------------------------------------------------------------------- */
/* madrip watch                                                          */
/* --------------------------------------------------------------------- */

static struct watch_queue queue;

/* On the watch's thread. */
static void watch_heard(void *opaque, madrip_watch_event event,
                        const char *device)
{
    (void)opaque;
    watch_queue_put(&queue, event, device);
}

/* The worse of two exit statuses: failing over inexact over success. */
static int worse(int a, int b)
{
    int ra = a == EXIT_SUCCESS ? 0 : a == EXIT_INEXACT ? 1 : 2;
    int rb = b == EXIT_SUCCESS ? 0 : b == EXIT_INEXACT ? 1 : 2;
    return ra >= rb ? a : b;
}

static void stamp(FILE *f)
{
    time_t now = time(NULL);
    char t[16];
    struct tm *tm = localtime(&now);
    if (tm && strftime(t, sizeof(t), "%H:%M:%S", tm))
        fprintf(f, "%s ", t);
}

/* Rip @device's disc (a drive's: --eject opens its tray after), the
 * worse of @ret and how it went. */
static int watch_rip(struct options *o, const char *device, int ret)
{
    stamp(stderr);
    fprintf(stderr, _("Ripping the disc in %s\n"), device);
    int r = rip_disc(o, device);
    watch_queue_ripped(&queue, device);
    if (interrupted)
        return worse(ret, r);
    stamp(stderr);
    fprintf(stderr, "%s %s\n",
            r == EXIT_SUCCESS   ? _("Ripped, exactly:")
            : r == EXIT_INEXACT ? _("Ripped, not exactly:")
                                : _("Not ripped:"),
            device);
    if (o->watch_eject) {
        madrip_error err;
        if (madrip_drive_eject(o->ctx, device, &err) != MADRIP_OK)
            fprintf(stderr, _("madrip: %s\n"), err.message);
    }
    return worse(ret, r);
}

static int cmd_watch(struct options *o)
{
    if (o->watch_rip && !have_output(o))
        return EXIT_USAGE;
    watch_queue_init(&queue);
    madrip_watch_options wo;
    madrip_watch_options_init(&wo);
    wo.callback = watch_heard;
    madrip_error err;
    madrip_watch *w = madrip_watch_new(o->ctx, &wo, &err);
    if (!w) {
        fprintf(stderr, _("madrip: %s\n"), err.message);
        watch_queue_destroy(&queue);
        return err.status == MADRIP_ERR_UNSUPPORTED ? EXIT_CANNOT
                                                    : EXIT_FAILURE;
    }
    if (!o->quiet) {
        fprintf(
            stderr, _("Watching the drives (%s)%s; Ctrl-C stops.\n"),
            madrip_watch_method_get((size_t)madrip_watch_get_method(w))->name,
            o->watch_rip ? _(", ripping each disc put in") : "");
    }

    int ret = EXIT_SUCCESS;
    /* With --rip, the discs already in, of the drive asked for or every
     * one: ripped first, as if just put in. */
    if (o->watch_rip) {
        char **drives = madrip_drive_list(o->ctx, NULL);
        for (char **d = drives; d && *d && !interrupted; d++) {
            if (o->device && !watch_same_drive(o->device, *d))
                continue;
            madrip_drive *drive = madrip_drive_open(o->ctx, *d, NULL);
            madrip_toc toc;
            madrip_toc_init(&toc);
            bool disc =
                drive && madrip_read_toc(drive, &toc, NULL) == MADRIP_OK;
            madrip_drive_close(drive);
            if (disc)
                ret = watch_rip(o, *d, ret);
        }
        madrip_drive_list_free(drives);
    }

    /* English in every language: standard output is for scripts to
     * read. */
    static const char *const said[] = {"disc arrived", "disc removed",
                                       "drive added", "drive removed"};
    while (!interrupted) {
        struct watch_news n;
        if (!watch_queue_next(&queue, &n, 250))
            continue;
        FILE *out = o->watch_rip ? stderr : stdout;
        if (!o->watch_rip || !o->quiet) {
            stamp(out);
            fprintf(out, "%s %s\n", said[n.event], n.device);
            fflush(out);
        }
        if (!o->watch_rip)
            continue;
        switch (watch_queue_action(&queue, &n, o->device)) {
        case WATCH_RIP:
            ret = watch_rip(o, n.device, ret);
            break;
        case WATCH_RIPPED_ALREADY:
            /* Its arrival come after the rip started: the disc ripped
             * at the start, put in just before. */
            if (!o->quiet) {
                stamp(stderr);
                fprintf(stderr, _("Ripped already, not taken out since: %s\n"),
                        n.device);
            }
            break;
        case WATCH_NOTHING:
            break;
        }
    }
    madrip_watch_free(w);
    if (queue.dropped)
        fprintf(stderr, _("madrip: %zu events came too fast to keep\n"),
                queue.dropped);
    watch_queue_destroy(&queue);
    return ret;
}

static bool parse_level(const char *s, madrip_paranoia *level)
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
static bool take(int argc, char **argv, int *i, const char *s, const char *l,
                 const char **value)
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
        fprintf(stderr, _("madrip: %s needs a value\n"), a);
        exit(EXIT_USAGE);
    }
    *value = argv[++*i];
    return true;
}

/* --------------------------------------------------------------------- */
/* The configuration file                                                 */

/* @s in lower case, into @out, for the words the configuration takes in
 * any case: A to Z alone, whatever LC_CTYPE says (in Turkish, 'I' is not
 * lowered to 'i'). */
static const char *lowered(const char *s, char *out, size_t size)
{
    size_t i = 0;
    for (; s[i] && i < size - 1; i++)
        out[i] = s[i] >= 'A' && s[i] <= 'Z' ? (char)(s[i] - 'A' + 'a') : s[i];
    out[i] = '\0';
    return out;
}

static void config_warning(void *opaque, const madrip_error *warning)
{
    (void)opaque;
    fprintf(stderr, _("madrip: warning: %s\n"), warning->message);
}

/* A copy of @s, malloc'd; NULL for NULL. */
static char *copy_string(const char *s)
{
    char *p = s ? malloc(strlen(s) + 1) : NULL;
    if (p)
        strcpy(p, s);
    return p;
}

/* Which configuration file to read: --config's, else the first there of
 * the one next to the program, the user's and the system's
 * (malloc'd; NULL if there is none). */
/* A setting as true or false; false where there is none. */
static bool setting_bool(const madrip_settings *s, const char *section,
                         const char *key)
{
    bool b = false;
    return madrip_settings_get_bool(s, section, key, &b) && b;
}

static char *config_to_read(const struct options *o, madrip_config_place *place,
                            bool *given)
{
    *given = o->config_path != NULL;
    if (*given)
        return copy_string(o->config_path);
    madrip_error err;
    char *dir = NULL, *path = NULL;
    if (madrip_app_program_dir(&dir, &err) != MADRIP_OK)
        dir = NULL; /* then not next to the program */
    if (madrip_config_find(dir, &path, place, &err) != MADRIP_OK)
        fprintf(stderr, _("madrip: %s\n"), err.message);
    madrip_app_free(dir);
    char *copy = copy_string(path);
    madrip_app_free(path);
    return copy;
}

/* A path setting, "~/" expanded: the settings'. */
static const char *setting_path(struct options *o, const char *section,
                                const char *key)
{
    madrip_error err;
    const char *path = NULL;
    if (madrip_settings_get_path(o->rip_settings, section, key, &path, &err) !=
        MADRIP_OK) {
        fprintf(stderr, _("madrip: %s\n"), err.message);
        return madrip_settings_get(o->rip_settings, section, key, NULL);
    }
    return path;
}

/* One option given on the command line, checked, into @overrides. */
static bool override(struct options *o, madrip_config *overrides,
                     const char *section, const char *key, const char *value)
{
    madrip_error err;
    if (madrip_config_check_value(o->ctx, section, key, value, &err) ==
            MADRIP_OK &&
        madrip_config_set(overrides, section, key, value, &err) == MADRIP_OK)
        return true;
    /* Named as it was given: the option, not the setting. */
    const madrip_config_key *k = madrip_config_schema_find(section, key);
    if (k && k->option)
        fprintf(stderr, _("madrip: %.*s: %s\n"), (int)strcspn(k->option, ","),
                k->option, err.message);
    else
        fprintf(stderr, _("madrip: %s\n"), err.message);
    return false;
}

static const char *tri(int value)
{
    return value < 0 ? NULL : value ? "true" : "false";
}

/* The settings: the configuration file, the command line over it, the
 * defaults under both; then what the rest of madrip reads, from them. */
static int given_settings(struct options *o, madrip_config *overrides);
static int read_settings(struct options *o);

static int load_settings(struct options *o)
{
    madrip_error err;
    madrip_config *overrides = madrip_config_new(&err);
    if (!overrides) {
        fprintf(stderr, _("madrip: %s\n"), err.message);
        return EXIT_FAILURE;
    }
    /* The file first, alone: its command formats ([command.NAME]) are
     * then the context's, for -f and -O to name.  Its warnings once. */
    int ret = EXIT_SUCCESS;
    bool warned = false;
    if (!o->no_config) {
        madrip_settings_options fo;
        madrip_settings_options_init(&fo);
        fo.path = o->config_path;
        fo.warn = config_warning;
        madrip_settings *file = madrip_settings_new(o->ctx, &fo, &err);
        if (!file) {
            fprintf(stderr, _("madrip: %s\n"), err.message);
            ret =
                err.status == MADRIP_ERR_NO_MEMORY ? EXIT_FAILURE : EXIT_USAGE;
        }
        madrip_settings_free(file);
        warned = true;
    }
    if (ret == EXIT_SUCCESS)
        ret = given_settings(o, overrides);
    if (ret == EXIT_SUCCESS) {
        madrip_settings_options so;
        madrip_settings_options_init(&so);
        so.no_file = o->no_config;
        so.path = o->config_path;
        so.overrides = overrides;
        so.tags = o->tags;
        so.warn = warned ? NULL : config_warning;
        o->rip_settings = madrip_settings_new(o->ctx, &so, &err);
        o->first_settings = o->rip_settings;
        if (!o->rip_settings) {
            fprintf(stderr, _("madrip: %s\n"), err.message);
            ret =
                err.status == MADRIP_ERR_NO_MEMORY ? EXIT_FAILURE : EXIT_USAGE;
        }
    }
    madrip_config_free(overrides);
    if (ret == EXIT_SUCCESS)
        madrip_settings_network_setup(o->rip_settings, o->ctx);
    return ret == EXIT_SUCCESS ? read_settings(o) : ret;
}

/* The options given, into @overrides. */
static int given_settings(struct options *o, madrip_config *overrides)
{
    madrip_error err;
    /* The options given. */
    static const char *const levels[] = {
        [MADRIP_PARANOIA_OFF] = "off",
        [MADRIP_PARANOIA_OVERLAP] = "overlap",
        [MADRIP_PARANOIA_FULL] = "full",
    };
    char retries[16];
    snprintf(retries, sizeof(retries), "%d", o->retries);
    const struct {
        const char *section, *key, *value;
    } given[] = {
        {"drive", "device", o->device},
        {"drive", "offset", o->offset},
        {"drive", "paranoia",
         o->paranoia != MADRIP_PARANOIA_AUTO ? levels[o->paranoia] : NULL},
        {"drive", "plain-first", tri(o->plain_first)},
        {"verify", "repair", tri(o->repair)},
        {"drive", "speed", o->speed},
        {"drive", "paranoia-speed", o->paranoia_speed},
        {"drive", "secure-read", o->secure_read},
        {"drive", "passes", o->passes},
        {"drive", "retries", o->retries ? retries : NULL},
        {"output", "directory", o->output},
        {"output", "format", o->formats},
        {"output", "naming", o->naming},
        {"output", "album-naming", o->album_naming},
        {"output", "after", o->after},
        {"metadata", "providers", o->metadata},
        {"accuraterip", "server", o->accuraterip_server},
        {"verify", "methods", o->verify},
        {"ctdb", "server", o->ctdb_server},
        {"ctdb", "parity-server", o->ctdb_parity_server},
        {"replaygain", "enabled", tri(o->replaygain)},
        {"replaygain", "peak",
         o->true_peak < 0 ? NULL
         : o->true_peak   ? "true"
                          : "sample"},
        {"output", "single-file", tri(o->single_file)},
        {"output", "overwrite", tri(o->overwrite)},
        {"output", "resume", tri(o->resume)},
        {"output", "deemphasis", o->deemphasis},
        {"output", "data-tracks", o->data_tracks},
        {"cover", "enabled", tri(o->cover_art)},
        {"network", "offline", tri(o->offline)},
        {"network", "timeout", o->timeout},
        {"cover", "embed", tri(o->cover_embed)},
        {"cover", "size", o->cover_size},
        {"cover", "file", o->cover_file},
        {"cover", "server", o->cover_server},
        {"cli", "quiet", tri(o->quiet)},
    };
    for (size_t i = 0; i < sizeof(given) / sizeof(given[0]); i++)
        if (given[i].value && !override(o, overrides, given[i].section,
                                        given[i].key, given[i].value))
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
                fprintf(stderr,
                        _("madrip: %s takes %s:NAME=VALUE, not "
                          "\"%s\"\n"),
                        pass ? "-M" : "-O", pass ? "PROVIDER" : "FORMAT", s);
                return EXIT_USAGE;
            }
            snprintf(section, sizeof(section), "%s.%s",
                     pass ? "metadata" : "format", name);
            if (madrip_config_check_value(o->ctx, section, option, value,
                                          &err) != MADRIP_OK ||
                madrip_config_set(overrides, section, option, value, &err) !=
                    MADRIP_OK) {
                fprintf(stderr, _("madrip: %s %s: %s\n"), pass ? "-M" : "-O", s,
                        err.message);
                return EXIT_USAGE;
            }
        }
    }
    return EXIT_SUCCESS;
}

/* What the rest of madrip reads, from the settings. */
static int read_settings(struct options *o)
{
    const madrip_settings *st = o->rip_settings;
    madrip_settings_source source;
    char word[16];
    o->device = setting_path(o, "drive", "device");
    o->offset = madrip_settings_get(st, "drive", "offset", NULL);
    o->verify_methods = madrip_settings_get(st, "verify", "methods", NULL);
    o->ctdb_server = madrip_settings_get(st, "ctdb", "server", NULL);
    o->ctdb_parity_server =
        madrip_settings_get(st, "ctdb", "parity-server", NULL);
    const char *level = madrip_settings_get(st, "drive", "paranoia", NULL);
    o->paranoia = MADRIP_PARANOIA_AUTO; /* by the drive */
    if (level)
        parse_level(lowered(level, word, sizeof(word)), &o->paranoia);
    long retries = 20;
    madrip_settings_get_int(st, "drive", "retries", &retries);
    o->retries = (int)retries;
    o->output = setting_path(o, "output", "directory");
    o->formats = madrip_settings_get(st, "output", "format", NULL);
    o->naming = madrip_settings_get(st, "output", "naming", NULL);
    o->album_naming = madrip_settings_get(st, "output", "album-naming", NULL);
    o->after = madrip_settings_get(st, "output", "after", NULL);
    o->metadata = madrip_settings_get(st, "metadata", "providers", &source);
    o->metadata_by_default = source == MADRIP_SETTINGS_SOURCE_DEFAULT;
    o->accuraterip_server =
        madrip_settings_get(st, "accuraterip", "server", NULL);
    o->replaygain = setting_bool(st, "replaygain", "enabled");
    const char *peak = madrip_settings_get(st, "replaygain", "peak", NULL);
    o->true_peak = strcmp(lowered(peak, word, sizeof(word)), "sample") != 0;
    o->quiet = setting_bool(st, "cli", "quiet");
    /* The file's, each -v adding one. */
    long v = 0;
    madrip_settings_get_int(st, "cli", "verbose", &v);
    v += o->verbose;
    o->verbose = v < 0 ? 0 : v > 2 ? 2 : (int)v;
    return EXIT_SUCCESS;
}

/* "format.flac.compression-level" into its section and key, at the last
 * dot. */
static bool split_key(const char *s, char *section, size_t size,
                      const char **key)
{
    const char *dot = strrchr(s, '.');
    if (!dot || dot == s || !dot[1] || (size_t)(dot - s) >= size) {
        fprintf(stderr,
                _("madrip: \"%s\" is not SECTION.KEY, such as "
                  "output.format\n"),
                s);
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
    for (size_t i = 0; madrip_config_schema_get(i); i++) {
        const madrip_config_key *k = madrip_config_schema_get(i);
        const char *v = madrip_config_get(c, k->section, k->key);
        printf("\n%s.%s", k->section, k->key);
        if (v)
            printf(" = %s\n", v);
        else if (k->fallback)
            printf(_(" = %s  (the default)\n"), k->fallback);
        else
            printf(_("  (not set)\n"));
        char about[512];
        /* No option on the command line: the window's. */
        snprintf(about, sizeof(about), "%s: %s",
                 k->option ? k->option : _("the window's"), k->description);
        print_wrapped(about, 4);
    }
    /* Formats' and providers' options, tags, and what madrip does not
     * know. */
    bool header = false;
    const char *section;
    for (size_t s = 0; (section = madrip_config_section_at(c, s)); s++) {
        const char *key, *value;
        for (size_t i = 0;
             madrip_config_entry_at(c, section, i, &key, &value, NULL); i++) {
            if (madrip_config_schema_find(section, key))
                continue;
            if (!header) {
                printf(_("\n# Options of formats and metadata providers "
                         "(madrip formats lists them), and tags\n"));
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
        fprintf(stderr, _("madrip: config: --no-config leaves no "
                          "configuration file to work on\n"));
        return EXIT_USAGE;
    }
    /* Read the file in use; write it too, unless it is the system's,
     * which is not the user's to change: then the user's, starting from
     * it.  With none, the user's, which saving makes. */
    bool given;
    madrip_config_place place = MADRIP_CONFIG_PLACE_USER;
    char *found = config_to_read(o, &place, &given);
    char *default_path = NULL;
    if (!found || (!given && place == MADRIP_CONFIG_PLACE_SYSTEM)) {
        if (madrip_config_user_path(&default_path, &err) != MADRIP_OK) {
            fprintf(stderr, _("madrip: %s\n"), err.message);
            free(found);
            return EXIT_FAILURE;
        }
    }
    const char *read_path = found ? found : default_path;
    const char *path = default_path ? default_path : found;
    const char *where = given    ? _("given")
                        : !found ? _("not there yet")
                        : place == MADRIP_CONFIG_PLACE_PROGRAM
                            ? _("next to madrip")
                        : place == MADRIP_CONFIG_PLACE_USER ? _("yours")
                                                            : _("the system's");

    const char *verb = argc ? argv[0] : "list";
    int args = strcmp(verb, "get") == 0 || strcmp(verb, "unset") == 0 ? 1
               : strcmp(verb, "set") == 0 || strcmp(verb, "add") == 0 ? 2
                                                                      : 0;
    bool known = args || strcmp(verb, "list") == 0 || strcmp(verb, "path") == 0;
    if (!known || (argc && argc != 1 + args)) {
        if (known)
            fprintf(stderr,
                    P_("madrip: config %s takes %d argument\n",
                       "madrip: config %s takes %d arguments\n", args),
                    verb, args);
        else
            fprintf(stderr, _("madrip: config: unknown action \"%s\"\n"), verb);
        free(found);
        madrip_app_free(default_path);
        return EXIT_USAGE;
    }
    if (strcmp(verb, "path") == 0) {
        /* The file madrip reads, or where one would go. */
        printf("%s\n", read_path);
        free(found);
        madrip_app_free(default_path);
        return EXIT_SUCCESS;
    }

    madrip_config *c = madrip_config_load(read_path, true, &err);
    if (!c) {
        fprintf(stderr, _("madrip: %s\n"), err.message);
        free(found);
        madrip_app_free(default_path);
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
            fprintf(stderr,
                    _("madrip: config: wrote %s, from the system's "
                      "%s, which it now stands for\n"),
                    path, found);
        if (st != MADRIP_OK) {
            fprintf(stderr, _("madrip: %s\n"), err.message);
            ret = st == MADRIP_ERR_INVALID_ARGUMENT ? EXIT_USAGE : EXIT_FAILURE;
        }
    }
    madrip_config_free(c);
    free(found);
    madrip_app_free(default_path);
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
            usage();
            return EXIT_SUCCESS;
        } else if (strcmp(a, "-V") == 0 || strcmp(a, "--version") == 0) {
            /* With the libraries, for a bug report; then, as GNU
             * programs say it, whose and under what. */
            printf("madrip %s\n", madrip_version());
            const madrip_component *c;
            for (size_t k = 0; (c = madrip_component_get(k)); k++)
                printf("  %-18s %-28s %s\n", c->name, c->version, c->license);
            printf(_("\nCopyright (C) %s %s\n"
                     "License GPLv3+: GNU GPL version 3 or later <%s>.\n"
                     "This is free software: you are free to change and "
                     "redistribute it.\n"
                     "There is NO WARRANTY, to the extent permitted by law.\n"),
                   MADRIP_COPYRIGHT_YEARS, MADRIP_COPYRIGHT_HOLDER,
                   "https://gnu.org/licenses/gpl.html");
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
        } else if (take(argc, argv, &i, NULL, "--verify", &v)) {
            o->verify = v;
        } else if (take(argc, argv, &i, NULL, "--speed", &v)) {
            o->speed = v;
        } else if (take(argc, argv, &i, NULL, "--paranoia-speed", &v)) {
            o->paranoia_speed = v;
        } else if (take(argc, argv, &i, NULL, "--secure-read", &v)) {
            o->secure_read = v;
        } else if (take(argc, argv, &i, NULL, "--passes", &v)) {
            o->passes = v;
        } else if (strcmp(a, "--plain-first") == 0) {
            o->plain_first = 1;
        } else if (strcmp(a, "--no-plain-first") == 0) {
            o->plain_first = 0;
        } else if (strcmp(a, "--repair") == 0) {
            o->repair = 1;
        } else if (strcmp(a, "--no-repair") == 0) {
            o->repair = 0;
        } else if (take(argc, argv, &i, NULL, "--log", &v)) {
            o->verify_log = v;
        } else if (take(argc, argv, &i, NULL, "--ctdb-server", &v)) {
            o->ctdb_server = v;
        } else if (take(argc, argv, &i, NULL, "--ctdb-parity-server", &v)) {
            o->ctdb_parity_server = v;
        } else if (take(argc, argv, &i, NULL, "--offset", &v)) {
            o->offset = v;
        } else if (take(argc, argv, &i, NULL, "--accuraterip-server", &v)) {
            o->accuraterip_server = v;
        } else if (take(argc, argv, &i, NULL, "--deemphasis", &v)) {
            o->deemphasis = v;
        } else if (take(argc, argv, &i, NULL, "--data-tracks", &v)) {
            o->data_tracks = v;
        } else if (strcmp(a, "--rip") == 0) {
            o->watch_rip = true;
        } else if (strcmp(a, "--eject") == 0) {
            o->watch_eject = true;
        } else if (strcmp(a, "--save") == 0) {
            o->offset_save = true;
        } else if (strcmp(a, "--test") == 0) {
            o->test = true;
        } else if (strcmp(a, "--overwrite") == 0) {
            o->overwrite = 1;
        } else if (strcmp(a, "--no-overwrite") == 0) {
            o->overwrite = 0;
        } else if (strcmp(a, "--resume") == 0) {
            o->resume = 1;
        } else if (strcmp(a, "--no-resume") == 0) {
            o->resume = 0;
        } else if (strcmp(a, "--single-file") == 0) {
            o->single_file = 1;
        } else if (strcmp(a, "--no-single-file") == 0) {
            o->single_file = 0;
        } else if (strcmp(a, "--offline") == 0) {
            o->offline = 1;
        } else if (strcmp(a, "--no-offline") == 0) {
            o->offline = 0;
        } else if (take(argc, argv, &i, NULL, "--timeout", &v)) {
            o->timeout = v;
        } else if (strcmp(a, "--cover-art") == 0) {
            o->cover_art = 1;
        } else if (strcmp(a, "--no-cover-art") == 0) {
            o->cover_art = 0;
        } else if (strcmp(a, "--cover-embed") == 0) {
            o->cover_embed = 1;
        } else if (strcmp(a, "--no-cover-embed") == 0) {
            o->cover_embed = 0;
        } else if (take(argc, argv, &i, NULL, "--cover-size", &v)) {
            o->cover_size = v;
        } else if (take(argc, argv, &i, NULL, "--cover-file", &v)) {
            o->cover_file = v;
        } else if (take(argc, argv, &i, NULL, "--cover-art-server", &v)) {
            o->cover_server = v;
        } else if (strcmp(a, "--no-replaygain") == 0) {
            o->replaygain = 0;
        } else if (strcmp(a, "--replaygain") == 0) {
            o->replaygain = 1;
        } else if (take(argc, argv, &i, NULL, "--peak", &v)) {
            if (strcmp(v, "true") == 0 || strcmp(v, "sample") == 0) {
                o->true_peak = strcmp(v, "true") == 0;
            } else {
                fprintf(stderr, _("madrip: --peak is true or sample\n"));
                return EXIT_USAGE;
            }
        } else if (take(argc, argv, &i, "-d", "--device", &v)) {
            o->device = v;
        } else if (take(argc, argv, &i, "-t", "--tracks", &v)) {
            o->tracks = v;
        } else if (take(argc, argv, &i, "-o", "--output", &v)) {
            o->output = v;
            o->output_given = true;
        } else if (take(argc, argv, &i, "-f", "--format", &v)) {
            o->formats = v;
        } else if (take(argc, argv, &i, "-O", "--option", &v)) {
            if (o->setting_count == MAX_SETTINGS) {
                fprintf(stderr, _("madrip: too many -O\n"));
                return EXIT_USAGE;
            }
            o->settings[o->setting_count++] = v;
        } else if (take(argc, argv, &i, NULL, "--album-naming", &v)) {
            o->album_naming = v;
        } else if (take(argc, argv, &i, NULL, "--after", &v)) {
            o->after = v;
        } else if (take(argc, argv, &i, "-n", "--naming", &v)) {
            o->naming = v;
        } else if (take(argc, argv, &i, "-m", "--metadata", &v)) {
            o->metadata = v;
        } else if (take(argc, argv, &i, "-M", "--metadata-option", &v)) {
            if (o->provider_setting_count == MAX_SETTINGS) {
                fprintf(stderr, _("madrip: too many -M\n"));
                return EXIT_USAGE;
            }
            o->provider_settings[o->provider_setting_count++] = v;
        } else if (take(argc, argv, &i, NULL, "--search-artist", &v)) {
            o->search_artist = v;
        } else if (take(argc, argv, &i, NULL, "--search-title", &v)) {
            o->search_title = v;
        } else if (take(argc, argv, &i, NULL, "--release", &v)) {
            char *end;
            long n = strtol(v, &end, 10);
            if (*v == '\0' || *end || n < 1 || n > 1000) {
                fprintf(stderr, _("madrip: bad release number \"%s\"\n"), v);
                return EXIT_USAGE;
            }
            o->release = (int)n;
        } else if (take(argc, argv, &i, NULL, "--track-tag", &v)) {
            if (o->track_tag_count == MAX_SETTINGS) {
                fprintf(stderr, _("madrip: too many --track-tag\n"));
                return EXIT_USAGE;
            }
            o->track_tags[o->track_tag_count++] = v;
        } else if (take(argc, argv, &i, "-T", "--tag", &v)) {
            const char *eq = strchr(v, '=');
            char key[128];
            size_t n = eq ? (size_t)(eq - v) : 0;
            if (!eq || n == 0 || n >= sizeof(key)) {
                fprintf(stderr, _("madrip: -T takes KEY=VALUE, not \"%s\"\n"),
                        v);
                return EXIT_USAGE;
            }
            memcpy(key, v, n);
            key[n] = '\0';
            madrip_error e;
            if (madrip_tags_add(o->tags, key, eq + 1, &e) != MADRIP_OK) {
                fprintf(stderr, _("madrip: -T %s: %s\n"), v, e.message);
                return e.status == MADRIP_ERR_NO_MEMORY ? EXIT_FAILURE
                                                        : EXIT_USAGE;
            }
        } else if (take(argc, argv, &i, "-p", "--paranoia", &v)) {
            if (!parse_level(v, &o->paranoia)) {
                fprintf(stderr, _("madrip: unknown paranoia level \"%s\"\n"),
                        v);
                return EXIT_USAGE;
            }
        } else if (take(argc, argv, &i, "-r", "--retries", &v)) {
            char *end;
            long n = strtol(v, &end, 10);
            if (*v == '\0' || *end || n < 1 || n > 1000) {
                fprintf(stderr, _("madrip: bad retry count \"%s\"\n"), v);
                return EXIT_USAGE;
            }
            o->retries = (int)n;
        } else if (a[0] == '-' && a[1]) {
            fprintf(stderr, _("madrip: unknown option \"%s\"\n"), a);
            try_help();
            return EXIT_USAGE;
        } else if (command && strcmp(command, "verify") == 0 &&
                   !o->verify_cue) {
            o->verify_cue = a;
        } else if (command && strcmp(command, "repair") == 0 &&
                   !o->repair_cue) {
            o->repair_cue = a;
        } else if (!command && strcmp(a, "check-log") == 0) {
            /* What follows is logs; no option before it changes it. */
            return cmd_check_log(argc, argv, i + 1);
        } else if (!command) {
            command = a;
            if (strcmp(a, "config") == 0) {
                /* What follows is the command's: a value may start with
                 * '-' (an offset, say). */
                rest = i + 1;
                break;
            }
        } else {
            fprintf(stderr, _("madrip: unexpected \"%s\"\n"), a);
            return EXIT_USAGE;
        }
    }

    if (!command) {
        fputs(_("madrip: no command given\n"), stderr);
        try_help();
        return EXIT_USAGE;
    }
    if (strcmp(command, "config") == 0)
        return cmd_config(o, argc - rest, argv + rest);
    /* --rip and --eject are watch's; what picks a disc's release or tags,
     * one disc's. */
    bool watching = strcmp(command, "watch") == 0;
    if (o->offset_save && strcmp(command, "offset") != 0) {
        fprintf(stderr, _("madrip: --save is for madrip offset\n"));
        return EXIT_USAGE;
    }
    if ((o->watch_rip && !watching) || (o->watch_eject && !o->watch_rip)) {
        fprintf(stderr, _("madrip: %s\n"),
                o->watch_rip ? _("--rip is for madrip watch")
                             : _("--eject is for madrip watch --rip"));
        return EXIT_USAGE;
    }
    if (watching && o->watch_rip &&
        (o->release || o->search_artist || o->search_title ||
         o->track_tag_count)) {
        fprintf(stderr, _("madrip: --release, --search-artist, "
                          "--search-title and --track-tag are one disc's, "
                          "not for madrip watch --rip\n"));
        return EXIT_USAGE;
    }
    int st = load_settings(o);
    if (st != EXIT_SUCCESS)
        return st;

    log_verbosity = o->verbose;
    log_quiet = o->quiet;
    madrip_ctx_set_log_handler(o->ctx, log_message, NULL);

    signal(SIGINT, on_signal);
#ifdef SIGTERM
    signal(SIGTERM, on_signal);
#endif

    if (strcmp(command, "drives") == 0)
        return cmd_drives(o);
    if (strcmp(command, "formats") == 0)
        return cmd_formats(o);
    if (strcmp(command, "toc") == 0)
        return cmd_toc(o);
    if (strcmp(command, "eject") == 0)
        return cmd_eject(o);
    if (strcmp(command, "lookup") == 0)
        return cmd_lookup(o);
    if (strcmp(command, "offset") == 0)
        return cmd_offset(o);
    if (strcmp(command, "rip") == 0)
        return cmd_rip(o);
    if (strcmp(command, "verify") == 0)
        return cmd_verify(o);
    if (strcmp(command, "repair") == 0)
        return cmd_repair(o);
    if (strcmp(command, "watch") == 0)
        return cmd_watch(o);

    fprintf(stderr, _("madrip: unknown command \"%s\"\n"), command);
    try_help();
    return EXIT_USAGE;
}

int main(int argc, char **argv)
{
#ifdef _WIN32
    argv = utf8_argv(&argc, argv);
#endif
    use_locale();
    struct options o = {0};
    o.paranoia = MADRIP_PARANOIA_AUTO;
    o.replaygain = -1;
    o.true_peak = -1;
    o.quiet = -1;
    o.single_file = -1;
    o.overwrite = -1;
    o.resume = -1;
    o.plain_first = -1;
    o.repair = -1;
    o.cover_art = -1;
    o.cover_embed = -1;
    o.offline = -1;
    madrip_error err;
    if (!(o.ctx = madrip_ctx_new(&err))) {
        fprintf(stderr, _("madrip: %s\n"), err.message);
        return EXIT_FAILURE;
    }
    if (!(o.tags = madrip_tags_new(NULL))) {
        fprintf(stderr, _("madrip: %s\n"), _("out of memory"));
        madrip_ctx_free(o.ctx);
        return EXIT_FAILURE;
    }
    int ret = run(argc, argv, &o);
    madrip_tags_free(o.tags);
    if (o.rip_settings != o.first_settings)
        madrip_settings_free(o.rip_settings);
    madrip_settings_free(o.first_settings);
    madrip_ctx_free(o.ctx);
    return ret;
}
