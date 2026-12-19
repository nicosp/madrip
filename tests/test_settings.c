/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * libmadrip-app's settings: overrides over the file over the defaults.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <madrip-app/madrip-app.h>

#include "app_internal.h" /* what the API leaves out */

static int failures;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__,   \
                    #cond);                                                    \
            failures++;                                                        \
        }                                                                      \
    } while (0)

#define CHECK_OK(call, err)                                                    \
    do {                                                                       \
        if ((call) != MADRIP_OK) {                                             \
            fprintf(stderr, "%s:%d: %s: %s\n", __FILE__, __LINE__, #call,      \
                    (err).message);                                            \
            failures++;                                                        \
        }                                                                      \
    } while (0)

/* A constructor's call: what it makes, set in @var, NULL a failure. */
#define CHECK_NEW(var, call, err)                                              \
    do {                                                                       \
        if (!((var) = (call))) {                                               \
            fprintf(stderr, "%s:%d: %s: %s\n", __FILE__, __LINE__, #call,      \
                    (err).message);                                            \
            failures++;                                                        \
        }                                                                      \
    } while (0)

#define FILE_NAME "test-settings.conf"

static void write_file(const char *text)
{
    FILE *f = fopen(FILE_NAME, "wb");
    if (!f) {
        failures++;
        return;
    }
    fputs(text, f);
    fclose(f);
}

static bool is(const char *got, const char *want)
{
    return got && strcmp(got, want) == 0;
}

static int warnings;
static madrip_code last_warning; /* its code */

static void count_warning(void *opaque, const madrip_error *warning)
{
    (void)opaque;
    last_warning = warning->code;
    warnings++;
}

/* Settings from @path (NULL: no file) with @overrides and @tags. */
static madrip_settings *make(madrip_ctx *ctx, const char *path,
                             const madrip_config *overrides,
                             const madrip_tags *tags, madrip_error *err)
{
    madrip_settings_options so;
    madrip_settings_options_init(&so);
    so.no_file = path == NULL;
    so.path = path;
    so.overrides = overrides;
    so.tags = tags;
    so.warn = count_warning;
    return madrip_settings_new(ctx, &so, err);
}

/* The file's text, or "" if it cannot be read. */
static void read_back(char *text, size_t size)
{
    text[0] = '\0';
    FILE *f = fopen(FILE_NAME, "rb");
    if (f) {
        text[fread(text, 1, size - 1, f)] = '\0';
        fclose(f);
    }
}

int main(void)
{
    madrip_error err;
    madrip_ctx *ctx = NULL;
    madrip_settings *s = NULL;
    if (!(ctx = madrip_ctx_new(&err)) ||
        !(s = make(ctx, NULL, NULL, NULL, &err))) {
        fprintf(stderr, "%s\n", err.message);
        return 1;
    }
    madrip_settings_source src;

    /* The defaults alone. */
    CHECK(madrip_settings_path(s, NULL) == NULL);
    CHECK(madrip_settings_file(s) == NULL);
    CHECK(is(madrip_settings_get(s, "drive", "retries", &src), "20"));
    CHECK(src == MADRIP_SETTINGS_SOURCE_DEFAULT);
    CHECK(madrip_settings_get(s, "drive", "device", &src) == NULL);
    CHECK(madrip_settings_get(s, "drive", "nothing", NULL) == NULL);
    const madrip_encoder_info *flac = madrip_encoder_find(NULL, "flac");
    CHECK(is(madrip_settings_get(s, "output", "format", NULL),
             flac && flac->available ? "flac" : "wav"));
    CHECK(is(madrip_settings_get(s, "verify", "methods", &src),
             MADRIP_VERIFY_DEFAULT));
    bool quiet = true;
    CHECK(madrip_settings_get_bool(s, "cli", "quiet", &quiet) && !quiet);
    bool unset = true;
    CHECK(!madrip_settings_get_bool(s, "cli", "no-such-key", &unset) && unset);
    long n = -1;
    CHECK(!madrip_settings_get_int(s, "drive", "offset", &n) &&
          n == -1); /* auto */
    CHECK(madrip_settings_tags(s) == NULL);
    /* No file read: nothing to save to. */
    CHECK(madrip_settings_save(s, "drive", "retries", "3", &err) == NULL &&
          err.status == MADRIP_ERR_UNSUPPORTED);
    madrip_settings_free(s);

    /* Options of a size it does not know. */
    madrip_settings_options small;
    madrip_settings_options_init(&small);
    small.size = sizeof(small.size);
    CHECK(madrip_settings_new(ctx, &small, &err) == NULL &&
          err.status == MADRIP_ERR_INVALID_ARGUMENT);

    /* The file over them. */
    write_file("[drive]\n"
               "retries = 5\n"
               "device = ~/disc.cue\n"
               "speed = 8\n"
               "paranoia-speed = max\n"
               "[verify]\n"
               "methods = CTDB,accuraterip\n"
               "[format.wav]\n"
               "[metadata.musicbrainz]\n"
               "interval = 2000\n"
               "[tags]\n"
               "COMMENT = file\n"
               "GENRE = Pop\n"
               "GENRE = Dance\n"
               "[elsewhere]\n"
               "k = v\n");
    warnings = 0;
    CHECK_NEW(s, make(ctx, FILE_NAME, NULL, NULL, &err), err);
    CHECK(warnings == 1); /* [elsewhere] */
    CHECK(last_warning == (madrip_code)MADRIP_APP_E_SECTION_UNKNOWN);
    madrip_config_place place = MADRIP_CONFIG_PLACE_USER;
    CHECK(is(madrip_settings_path(s, &place), FILE_NAME) &&
          place == MADRIP_CONFIG_PLACE_GIVEN);
    CHECK(madrip_settings_file(s) != NULL);
    CHECK(is(madrip_settings_get(s, "drive", "retries", &src), "5"));
    CHECK(src == MADRIP_SETTINGS_SOURCE_FILE);
    CHECK(madrip_settings_get_int(s, "drive", "retries", &n) && n == 5);
    {
        madrip_rip_options ro;
        CHECK_OK(madrip_settings_rip_options(s, &ro, &err), err);
        CHECK(ro.verify_count == 2 && ro.verify[0] == MADRIP_VERIFY_CTDB &&
              ro.verify[1] == MADRIP_VERIFY_ACCURATERIP);
        CHECK(ro.speed == 8 && ro.paranoia_speed == MADRIP_SPEED_MAX);
        CHECK(ro.device && strstr(ro.device, "/disc.cue"));
        /* A caller built with a newer header: what this build does not
         * know of its struct is the running libmadrip's defaults, zero
         * here, not what was there. */
        union {
            madrip_rip_options o;
            unsigned char bytes[sizeof(madrip_rip_options) + 64];
        } big;
        memset(&big, 0xa5, sizeof big);
        CHECK_OK(madrip_settings_rip_options_sized(s, &big.o, sizeof big, &err),
                 err);
        CHECK(big.o.size == sizeof big && big.o.speed == 8);
        bool zero = true;
        for (size_t i = sizeof(madrip_rip_options); i < sizeof big; i++)
            zero = zero && big.bytes[i] == 0;
        CHECK(zero);
    }
    /* Paths: "~/" expanded, for as long as the settings last. */
    const char *path = NULL, *again = NULL;
    CHECK_OK(madrip_settings_get_path(s, "drive", "device", &path, &err), err);
    CHECK(path && path[0] != '~' && strstr(path, "/disc.cue"));
    CHECK_OK(madrip_settings_get_path(s, "drive", "device", &again, &err), err);
    CHECK(again == path);
    CHECK(madrip_settings_get_path(s, "drive", "device", NULL, &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    /* Only the schema's paths. */
    CHECK(madrip_settings_get_path(s, "accuraterip", "server", &again, &err) ==
              MADRIP_ERR_INVALID_ARGUMENT &&
          again == NULL);
    /* No default: unset, not the current directory. */
    CHECK_OK(madrip_settings_get_path(s, "output", "directory", &again, &err),
             err);
    CHECK(again == NULL);

    /* Overrides over the file, checked as it is, and copied. */
    madrip_config *over = NULL;
    CHECK_NEW(over, madrip_config_new(&err), err);
    madrip_config_set(over, "drive", "retries", "7", &err);
    madrip_config_set(over, "drive", "device", "", &err);
    if (flac && flac->available)
        madrip_config_set(over, "format.flac", "compression-level", "3", &err);
    madrip_tags *added = madrip_tags_new(NULL);
    /* Tags: the first added for a key stands for the file's; more add. */
    CHECK(madrip_tags_add(added, "GENRE", "Rock", &err) == MADRIP_OK);
    CHECK(madrip_tags_add(added, "GENRE", "Jazz", &err) == MADRIP_OK);
    CHECK(madrip_tags_add(added, "MY TAG", "spaces are fine here", &err) ==
          MADRIP_OK);
    madrip_settings *o = NULL;
    CHECK_NEW(o, make(ctx, FILE_NAME, over, added, &err), err);
    madrip_config_set(over, "drive", "retries", "9", &err);
    madrip_tags_free(added);
    if (o) {
        CHECK(is(madrip_settings_get(o, "drive", "retries", &src), "7"));
        CHECK(src == MADRIP_SETTINGS_SOURCE_OVERRIDE);
        /* Empty is not set: the default drive. */
        CHECK_OK(madrip_settings_get_path(o, "drive", "device", &path, &err),
                 err);
        CHECK(path == NULL);
        const madrip_tags *t = madrip_settings_tags(o);
        size_t genres = 0;
        const char *key, *value;
        for (size_t i = 0; madrip_tags_at(t, i, &key, &value); i++) {
            if (strcmp(key, "GENRE") == 0) {
                CHECK(strcmp(value, genres ? "Jazz" : "Rock") == 0);
                genres++;
            }
        }
        CHECK(genres == 2);
        CHECK(is(madrip_tags_get(t, "COMMENT"), "file"));
        CHECK(is(madrip_tags_get(t, "MY TAG"), "spaces are fine here"));

        /* Options: the file's, then the overrides. */
        if (flac && flac->available) {
            madrip_output *out = NULL;
            CHECK_NEW(out, madrip_output_new(NULL, "flac", &err), err);
            CHECK_OK(madrip_settings_apply_output(o, out, &err), err);
            madrip_output_free(out);
        }
        const madrip_provider_info *mb = madrip_provider_find("musicbrainz");
        if (mb && mb->available) {
            madrip_provider *p = NULL;
            CHECK_NEW(p, madrip_provider_new(ctx, "musicbrainz", &err), err);
            CHECK_OK(madrip_settings_apply_provider(o, p, &err), err);
            madrip_provider_free(p);
        }
        madrip_settings_free(o);
    }
    /* A bad override fails them, naming it. */
    static const char *const bad[][3] = {{"drive", "retries", "0"},
                                         {"drive", "tracks", "1"},
                                         {"format.ogg", "q", "1"}};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        madrip_config *b = madrip_config_new(&err);
        madrip_config_set(b, bad[i][0], bad[i][1], bad[i][2], &err);
        CHECK(make(ctx, NULL, b, NULL, &err) == NULL &&
              err.status == MADRIP_ERR_INVALID_ARGUMENT);
        char named[64];
        snprintf(named, sizeof(named), "[%s] %s:", bad[i][0], bad[i][1]);
        CHECK(strstr(err.message, named) != NULL);
        madrip_config_free(b);
    }
    madrip_config_free(over);
    madrip_settings_free(s);

    /* Empty values: not set, so the defaults, but for text and paths,
     * where empty is a value. */
    {
        write_file("[drive]\nretries =\n[verify]\nmethods =\n"
                   "[gui]\nnotice-discs =\n[cover]\nfile =\n");
        madrip_settings *e = NULL;
        CHECK_NEW(e, make(ctx, FILE_NAME, NULL, NULL, &err), err);
        madrip_settings_source source;
        CHECK(is(madrip_settings_get(e, "drive", "retries", &source), "20") &&
              source == MADRIP_SETTINGS_SOURCE_DEFAULT);
        long r = 0;
        CHECK(madrip_settings_get_int(e, "drive", "retries", &r) && r == 20);
        CHECK(is(madrip_settings_get(e, "verify", "methods", NULL),
                 "accuraterip,ctdb"));
        CHECK(is(madrip_settings_get(e, "gui", "notice-discs", NULL),
                 madrip_config_schema_find("gui", "notice-discs")->fallback));
        CHECK(is(madrip_settings_get(e, "cover", "file", &source), "") &&
              source == MADRIP_SETTINGS_SOURCE_FILE);
        madrip_settings_free(e);
    }

    /* A drive's own settings: its section, named for it. */
    {
        madrip_drive_info info = {"Optiarc", "DVD RW AD-7740H", "A841"};
        madrip_drive_info odd = {"HL-DT-ST", "DVD+-RW GH50N.1", "A100"};
        madrip_drive_info none = {"", "", ""};
        char section[64];
        CHECK(madrip_settings_drive_section(&info, section, sizeof(section)) &&
              is(section, "drive.Optiarc_DVD_RW_AD-7740H"));
        CHECK(madrip_settings_drive_section(&odd, section, sizeof(section)) &&
              is(section, "drive.HL-DT-ST_DVD_-RW_GH50N_1"));
        CHECK(!madrip_settings_drive_section(&none, section, sizeof(section)));
        CHECK(!madrip_settings_drive_section(&info, section, 12));

        /* In a file: checked as [drive] offset is; other keys warned of. */
        write_file("[drive.Optiarc_DVD_RW_AD-7740H]\noffset = many\n");
        CHECK(make(ctx, FILE_NAME, NULL, NULL, &err) == NULL &&
              err.status == MADRIP_ERR_INVALID_ARGUMENT);
        CHECK(strstr(err.message, "[drive.Optiarc_DVD_RW_AD-7740H] offset"));
        write_file("# mine\n[drive.Some_Drive]\nspeed = 4\noffset = 6\n");
        warnings = 0;
        madrip_settings *d = NULL;
        CHECK_NEW(d, make(ctx, FILE_NAME, NULL, NULL, &err), err);
        CHECK(warnings == 1);

        /* Saved: into the file, the rest of it as it was; the settings
         * saved from stay as they were, and the new ones have it. */
        const char *drive = "drive.Optiarc_DVD_RW_AD-7740H";
        CHECK(madrip_settings_save(d, drive, "offset", "9999", &err) == NULL &&
              err.status == MADRIP_ERR_INVALID_ARGUMENT);
        madrip_settings *d2 = NULL;
        CHECK_NEW(d2, madrip_settings_save(d, drive, "offset", "48", &err),
                  err);
        CHECK(madrip_settings_get(d, drive, "offset", NULL) == NULL);
        CHECK(is(madrip_settings_get(d2, drive, "offset", NULL), "48"));
        CHECK(is(madrip_settings_path(d2, NULL), FILE_NAME));
        char text[256];
        read_back(text, sizeof(text));
        CHECK(is(text, "# mine\n[drive.Some_Drive]\nspeed = 4\noffset = 6\n"
                       "\n[drive.Optiarc_DVD_RW_AD-7740H]\noffset = 48\n"));

        /* A rip takes each drive's, as drive_options' lines; auto is
         * none, and what is not a drive's own setting (speed) is let be. */
        madrip_rip_options ro, before;
        CHECK_OK(madrip_settings_rip_options(d, &before, &err), err);
        CHECK(before.drive_options &&
              is(before.drive_options, "Some_Drive.offset=6\n"));
        CHECK_OK(madrip_settings_rip_options(d2, &ro, &err), err);
        CHECK(ro.offset_auto);
        CHECK(ro.drive_options &&
              is(ro.drive_options, "Some_Drive.offset=6\n"
                                   "Optiarc_DVD_RW_AD-7740H.offset=48\n"));
        madrip_settings *d3 = NULL;
        CHECK_NEW(d3, madrip_settings_save(d2, drive, "offset", "auto", &err),
                  err);
        CHECK_OK(madrip_settings_rip_options(d3, &ro, &err), err);
        CHECK(ro.drive_options &&
              is(ro.drive_options, "Some_Drive.offset=6\n"));
        madrip_settings_free(d2);
        /* What d's options point to lasts as long as d. */
        CHECK(is(before.drive_options, "Some_Drive.offset=6\n"));

        /* Its max-read: from 1 to madrip's own, which a rip asks for. */
        CHECK(madrip_settings_save(d3, drive, "max-read", "53", &err) == NULL &&
              err.status == MADRIP_ERR_INVALID_ARGUMENT);
        CHECK(madrip_settings_save(d3, drive, "max-read", "7", &err) == NULL &&
              err.status == MADRIP_ERR_INVALID_ARGUMENT);
        CHECK(madrip_settings_save(d3, drive, "read-size", "16", &err) ==
                  NULL &&
              err.status == MADRIP_ERR_INVALID_ARGUMENT);
        CHECK(strstr(err.message, "max-read") != NULL);
        madrip_settings *d4 = NULL;
        CHECK_NEW(d4, madrip_settings_save(d3, drive, "max-read", "52", &err),
                  err);
        CHECK_OK(madrip_settings_rip_options(d4, &ro, &err), err);
        CHECK(ro.drive_options &&
              strstr(ro.drive_options,
                     "Optiarc_DVD_RW_AD-7740H.max-read=52\n") != NULL);
        char name[64];
        CHECK(madrip_drive_info_name(&info, name, sizeof(name)) &&
              is(name, "Optiarc_DVD_RW_AD-7740H"));
        /* Outside a rip: a disc image has none. */
        madrip_settings_drive_setup(d4, NULL);
        madrip_settings_drive_setup(NULL, NULL);
        madrip_settings_free(d);
        madrip_settings_free(d3);
        madrip_settings_free(d4);

        /* Read back from the file: no warning, and a bad one refused. */
        madrip_settings *r = NULL;
        warnings = 0;
        CHECK_NEW(r, make(ctx, FILE_NAME, NULL, NULL, &err), err);
        CHECK(warnings == 1); /* [drive.Some_Drive] speed, as before */
        CHECK(is(madrip_settings_get(r, drive, "max-read", NULL), "52"));
        madrip_settings_free(r);
        write_file("[drive.Optiarc_DVD_RW_AD-7740H]\nmax-read = 64\n");
        CHECK(make(ctx, FILE_NAME, NULL, NULL, &err) == NULL &&
              err.status == MADRIP_ERR_INVALID_ARGUMENT);
        CHECK(strstr(err.message, "max-read") != NULL);
    }

    /* A bad file: no settings, and it says where. */
    write_file("[drive]\nretries = 9\n[replaygain]\npeak = loud\n");
    CHECK(make(ctx, FILE_NAME, NULL, NULL, &err) == NULL &&
          err.status == MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(strstr(err.message, FILE_NAME ":4: [replaygain] peak:") != NULL);
    /* A file named must be there. */
    remove(FILE_NAME);
    CHECK(make(ctx, FILE_NAME, NULL, NULL, &err) == NULL &&
          err.status == MADRIP_ERR_NOT_FOUND);

    madrip_ctx_free(ctx);
    if (failures)
        fprintf(stderr, "%d checks failed\n", failures);
    return failures ? 1 : 0;
}
