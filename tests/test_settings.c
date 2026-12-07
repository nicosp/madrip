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

static int failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, \
                    #cond);                                                  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

#define CHECK_OK(call, err)                                                  \
    do {                                                                     \
        if ((call) != MADRIP_OK) {                                           \
            fprintf(stderr, "%s:%d: %s: %s\n", __FILE__, __LINE__, #call,    \
                    (err).message);                                          \
            failures++;                                                      \
        }                                                                    \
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

static void count_warning(void *opaque, const char *message)
{
    (void)opaque;
    (void)message;
    warnings++;
}

int main(void)
{
    madrip_error err;
    madrip_ctx *ctx = NULL;
    madrip_settings *s = NULL;
    if (!(ctx = madrip_ctx_new(&err)) || !(s = madrip_settings_new(&err))) {
        fprintf(stderr, "%s\n", err.message);
        return 1;
    }
    madrip_setting_source src;

    /* The defaults alone. */
    CHECK(madrip_settings_path(s, NULL) == NULL);
    CHECK(madrip_settings_file(s) == NULL);
    CHECK(is(madrip_settings_get(s, "drive", "retries", &src), "20"));
    CHECK(src == MADRIP_SETTING_DEFAULT);
    CHECK(madrip_settings_get(s, "drive", "device", &src) == NULL);
    CHECK(madrip_settings_get(s, "drive", "nothing", NULL) == NULL);
    const madrip_encoder_info *flac = madrip_encoder_find("flac");
    CHECK(is(madrip_settings_get(s, "output", "format", NULL),
             flac && flac->available ? "flac" : "wav"));
    CHECK(is(madrip_settings_get(s, "verify", "methods", &src),
             MADRIP_VERIFY_DEFAULT));
    CHECK(!madrip_settings_get_bool(s, "cli", "quiet"));
    CHECK(madrip_settings_get_int(s, "drive", "offset", -1) == -1); /* auto */
    CHECK(madrip_settings_tags(s) == NULL);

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
    CHECK_OK(madrip_settings_load(s, FILE_NAME, ctx, count_warning, NULL,
                                  &err),
             err);
    CHECK(warnings == 1); /* [elsewhere] */
    CHECK(is(madrip_settings_path(s, NULL), FILE_NAME));
    CHECK(madrip_settings_file(s) != NULL);
    CHECK(is(madrip_settings_get(s, "drive", "retries", &src), "5"));
    CHECK(src == MADRIP_SETTING_FILE);
    CHECK(madrip_settings_get_int(s, "drive", "retries", 0) == 5);
    {
        madrip_rip_options ro;
        CHECK_OK(madrip_settings_rip_options(s, &ro, &err), err);
        CHECK(ro.verify_count == 2 && ro.verify[0] == MADRIP_VERIFY_CTDB &&
              ro.verify[1] == MADRIP_VERIFY_ACCURATERIP);
        CHECK(ro.speed == 8 && ro.paranoia_speed == MADRIP_SPEED_MAX);
    }
    const char *path = NULL;
    CHECK_OK(madrip_settings_get_path(s, "drive", "device", &path, &err),
             err);
    CHECK(path && path[0] != '~' && strstr(path, "/disc.cue"));
    /* Another key's leaves it be; the same key's again is the same. */
    const char *other = NULL, *again = NULL;
    CHECK_OK(madrip_settings_get_path(s, "output", "directory", &other, &err),
             err);
    CHECK(path && strstr(path, "/disc.cue"));
    CHECK_OK(madrip_settings_get_path(s, "drive", "device", &again, &err), err);
    CHECK(again && strstr(again, "/disc.cue"));
    CHECK(madrip_settings_get_path(s, "drive", "device", NULL, &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK_OK(madrip_settings_get_path(s, "accuraterip", "server", &path,
                                      &err),
             err);
    CHECK(path == NULL);
    /* Empty is not set: the default drive. */
    CHECK_OK(madrip_settings_override(s, ctx, "drive", "device", "", &err),
             err);
    CHECK_OK(madrip_settings_get_path(s, "drive", "device", &path, &err),
             err);
    CHECK(path == NULL);

    /* Overrides over the file, checked as it is. */
    CHECK_OK(madrip_settings_override(s, ctx, "drive", "retries", "7", &err),
             err);
    CHECK(is(madrip_settings_get(s, "drive", "retries", &src), "7"));
    CHECK(src == MADRIP_SETTING_OVERRIDE);
    CHECK(madrip_settings_override(s, ctx, "drive", "retries", "0", &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(is(madrip_settings_get(s, "drive", "retries", NULL), "7"));
    CHECK(madrip_settings_override(s, ctx, "drive", "tracks", "1", &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(madrip_settings_override(s, ctx, "format.ogg", "q", "1", &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);

    /* Tags: the first added for a key stands for the file's; more add. */
    const madrip_tags *t = madrip_settings_tags(s);
    CHECK(t && is(madrip_tags_get(t, "COMMENT"), "file"));
    CHECK(madrip_settings_add_tag(s, "GENRE", "Rock"));
    CHECK(madrip_settings_add_tag(s, "GENRE", "Jazz"));
    CHECK(madrip_settings_add_tag(s, "MY TAG", "spaces are fine here"));
    CHECK(!madrip_settings_add_tag(s, "A=B", "x"));
    t = madrip_settings_tags(s);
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

    /* Options: the file's, then the overrides; an error names the line. */
    if (flac && flac->available) {
        madrip_output *out = NULL;
        CHECK_NEW(out, madrip_output_new("flac", &err), err);
        CHECK_OK(madrip_settings_override(s, ctx, "format.flac",
                                          "compression-level", "3", &err),
                 err);
        CHECK_OK(madrip_settings_apply_output(s, out, &err), err);
        madrip_output_free(out);
    }
    const madrip_provider_info *mb = madrip_provider_find("musicbrainz");
    if (mb && mb->available) {
        madrip_provider *p = NULL;
        CHECK_NEW(p, madrip_provider_new(ctx, "musicbrainz", &err), err);
        CHECK_OK(madrip_settings_apply_provider(s, p, &err), err);
        madrip_provider_free(p);
    }

    /* Empty values: not set, so the defaults, but for text and paths,
     * where empty is a value. */
    {
        madrip_settings *e = madrip_settings_new(&err);
        CHECK(e != NULL);
        write_file("[drive]\nretries =\n[verify]\nmethods =\n"
                   "[gui]\nnotice-discs =\n[cover]\nfile =\n");
        CHECK_OK(madrip_settings_load(e, FILE_NAME, ctx, NULL, NULL, &err),
                 err);
        madrip_setting_source source;
        CHECK(is(madrip_settings_get(e, "drive", "retries", &source), "20") &&
              source == MADRIP_SETTING_DEFAULT);
        CHECK(madrip_settings_get_int(e, "drive", "retries", 0) == 20);
        CHECK(is(madrip_settings_get(e, "verify", "methods", NULL),
                 "accuraterip,ctdb"));
        CHECK(is(madrip_settings_get(e, "gui", "notice-discs", NULL),
                 madrip_config_schema_find("gui", "notice-discs")->fallback));
        CHECK(is(madrip_settings_get(e, "cover", "file", &source), "") &&
              source == MADRIP_SETTING_FILE);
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
        madrip_settings *d = NULL;
        CHECK_NEW(d, madrip_settings_new(&err), err);
        write_file("[drive.Optiarc_DVD_RW_AD-7740H]\noffset = many\n");
        CHECK(madrip_settings_load(d, FILE_NAME, ctx, NULL, NULL, &err) ==
              MADRIP_ERR_INVALID_ARGUMENT);
        CHECK(strstr(err.message, "[drive.Optiarc_DVD_RW_AD-7740H] offset"));
        /* Not loaded: nothing to save to. */
        CHECK(madrip_settings_save(d, ctx, "drive.X", "offset", "1", &err) ==
              MADRIP_ERR_UNSUPPORTED);
        write_file("# mine\n[drive.Some_Drive]\nspeed = 4\noffset = 6\n");
        warnings = 0;
        CHECK_OK(
            madrip_settings_load(d, FILE_NAME, ctx, count_warning, NULL, &err),
            err);
        CHECK(warnings == 1);

        /* Saved: into the file, the rest of it as it was, and taken. */
        CHECK(madrip_settings_save(d, ctx, "drive.Optiarc_DVD_RW_AD-7740H",
                                   "offset", "9999",
                                   &err) == MADRIP_ERR_INVALID_ARGUMENT);
        CHECK_OK(madrip_settings_save(d, ctx, "drive.Optiarc_DVD_RW_AD-7740H",
                                      "offset", "48", &err),
                 err);
        CHECK(is(madrip_settings_get(d, "drive.Optiarc_DVD_RW_AD-7740H",
                                     "offset", NULL),
                 "48"));
        char text[256] = "";
        FILE *f = fopen(FILE_NAME, "rb");
        if (f) {
            text[fread(text, 1, sizeof(text) - 1, f)] = '\0';
            fclose(f);
        }
        CHECK(is(text, "# mine\n[drive.Some_Drive]\nspeed = 4\noffset = 6\n"
                       "\n[drive.Optiarc_DVD_RW_AD-7740H]\noffset = 48\n"));

        /* A rip takes each drive's, as drive_options' lines; auto is
         * none, and what is not a drive's own setting (speed) is let be. */
        madrip_rip_options ro;
        CHECK_OK(madrip_settings_rip_options(d, &ro, &err), err);
        CHECK(ro.offset_auto);
        CHECK(ro.drive_options &&
              is(ro.drive_options, "Some_Drive.offset=6\n"
                                   "Optiarc_DVD_RW_AD-7740H.offset=48\n"));
        CHECK_OK(madrip_settings_save(d, ctx, "drive.Optiarc_DVD_RW_AD-7740H",
                                      "offset", "auto", &err),
                 err);
        CHECK_OK(madrip_settings_rip_options(d, &ro, &err), err);
        CHECK(ro.drive_options &&
              is(ro.drive_options, "Some_Drive.offset=6\n"));

        /* Its max-read: from 1 to madrip's own, which a rip asks for. */
        CHECK(madrip_settings_save(d, ctx, "drive.Optiarc_DVD_RW_AD-7740H",
                                   "max-read", "53",
                                   &err) == MADRIP_ERR_INVALID_ARGUMENT);
        CHECK(madrip_settings_save(d, ctx, "drive.Optiarc_DVD_RW_AD-7740H",
                                   "max-read", "7",
                                   &err) == MADRIP_ERR_INVALID_ARGUMENT);
        CHECK(madrip_settings_save(d, ctx, "drive.Optiarc_DVD_RW_AD-7740H",
                                   "read-size", "16",
                                   &err) == MADRIP_ERR_INVALID_ARGUMENT);
        CHECK(strstr(err.message, "max-read") != NULL);
        CHECK_OK(madrip_settings_save(d, ctx, "drive.Optiarc_DVD_RW_AD-7740H",
                                      "max-read", "52", &err),
                 err);
        CHECK_OK(madrip_settings_rip_options(d, &ro, &err), err);
        CHECK(ro.drive_options &&
              strstr(ro.drive_options,
                     "Optiarc_DVD_RW_AD-7740H.max-read=52\n") != NULL);
        char name[64];
        CHECK(madrip_drive_info_name(&info, name, sizeof(name)) &&
              is(name, "Optiarc_DVD_RW_AD-7740H"));
        /* Outside a rip: a disc image has none. */
        madrip_settings_drive_setup(d, NULL);
        madrip_settings_drive_setup(NULL, NULL);
        madrip_settings_free(d);

        /* Read back from the file: no warning, and a bad one refused. */
        madrip_settings *r = NULL;
        CHECK_NEW(r, madrip_settings_new(&err), err);
        warnings = 0;
        CHECK_OK(
            madrip_settings_load(r, FILE_NAME, ctx, count_warning, NULL, &err),
            err);
        CHECK(warnings == 1); /* [drive.Some_Drive] speed, as before */
        CHECK(is(madrip_settings_get(r, "drive.Optiarc_DVD_RW_AD-7740H",
                                     "max-read", NULL),
                 "52"));
        madrip_settings_free(r);
        write_file("[drive.Optiarc_DVD_RW_AD-7740H]\nmax-read = 64\n");
        CHECK_NEW(r, madrip_settings_new(&err), err);
        CHECK(madrip_settings_load(r, FILE_NAME, ctx, NULL, NULL, &err) ==
              MADRIP_ERR_INVALID_ARGUMENT);
        CHECK(strstr(err.message, "max-read") != NULL);
        madrip_settings_free(r);
    }

    /* A bad file: nothing of it is taken, and it says where. */
    write_file("[drive]\nretries = 9\n[replaygain]\npeak = loud\n");
    CHECK(madrip_settings_load(s, FILE_NAME, ctx, NULL, NULL, &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(strstr(err.message, FILE_NAME ":4: [replaygain] peak:") != NULL);
    CHECK(madrip_settings_file(s) == NULL);
    CHECK(is(madrip_settings_get(s, "drive", "retries", NULL), "7"));
    madrip_settings_override(s, ctx, "drive", "retries", "20", &err);
    /* Without the file, the tags added stay. */
    t = madrip_settings_tags(s);
    CHECK(t && madrip_tags_get(t, "COMMENT") == NULL &&
          is(madrip_tags_get(t, "GENRE"), "Rock"));
    /* A file named must be there. */
    remove(FILE_NAME);
    CHECK(madrip_settings_load(s, FILE_NAME, ctx, NULL, NULL, &err) ==
          MADRIP_ERR_NOT_FOUND);

    madrip_settings_free(s);
    madrip_ctx_free(ctx);
    if (failures)
        fprintf(stderr, "%d checks failed\n", failures);
    return failures ? 1 : 0;
}
