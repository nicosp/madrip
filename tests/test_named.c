/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Settings given as text (lib/src/named.c): the lines a format, provider
 * or drive is given, in order, and a drive's own offset and max-read.
 */

#include "named.h"

#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond);         \
            failures++;                                                        \
        }                                                                      \
    } while (0)

/* What set was called with, "key=value;" each. */
struct seen {
    char got[256];
    const char *refuse; /* a key to fail on, or NULL */
};

static madrip_status record(void *opaque, const char *key, const char *value,
                            madrip_error *err)
{
    struct seen *s = opaque;
    if (s->refuse && strcmp(key, s->refuse) == 0) {
        snprintf(err->message, sizeof(err->message), "no, thanks");
        err->status = MADRIP_ERR_INVALID_ARGUMENT;
        return MADRIP_ERR_INVALID_ARGUMENT;
    }
    size_t n = strlen(s->got);
    snprintf(s->got + n, sizeof(s->got) - n, "%s=%s;", key, value);
    return MADRIP_OK;
}

static void test_apply(void)
{
    madrip_error err;
    struct seen s = {"", NULL};
    /* Its lines, in order, in any case; others, and empty lines, let be;
     * a value may hold '=' and '.', and CR LF ends a line. */
    const char *text = "flac.compression-level=5\r\n"
                       "\n"
                       "mp3.quality=2\n"
                       "FLAC.comment=a=b.c\n"
                       "flac.empty=";
    CHECK(named_apply(text, "flac", record, &s, "format_options", &err) ==
          MADRIP_OK);
    CHECK(strcmp(s.got, "compression-level=5;comment=a=b.c;empty=;") == 0);
    s.got[0] = '\0';
    CHECK(named_apply(NULL, "flac", record, &s, "format_options", &err) ==
              MADRIP_OK &&
          s.got[0] == '\0');
    CHECK(named_apply(text, "fla", record, &s, "format_options", &err) ==
              MADRIP_OK &&
          s.got[0] == '\0');

    /* Its error, with the line's NAME.KEY. */
    s.refuse = "quality";
    CHECK(named_apply(text, "mp3", record, &s, "format_options", &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(strcmp(err.message, "format_options mp3.quality: no, thanks") == 0);

    /* Lines not NAME.KEY=VALUE, wherever they are. */
    static const char *const bad[] = {"flac",          "flac.level",
                                      ".level=1",      "flac.=1",
                                      "fl=ac.level=1", "flac.level=1\nmp3"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        CHECK(named_check(bad[i], "format_options", &err) ==
              MADRIP_ERR_INVALID_ARGUMENT);
        CHECK(strstr(err.message, "is not NAME.KEY=VALUE") != NULL);
        CHECK(named_apply(bad[i], "other", record, &s, "format_options",
                          &err) == MADRIP_ERR_INVALID_ARGUMENT);
    }
    CHECK(named_check(text, "format_options", &err) == MADRIP_OK);
    CHECK(named_check(NULL, "format_options", &err) == MADRIP_OK);
}

static void test_drive(void)
{
    madrip_error err;
    named_drive d;
    const char *text = "Some_Drive.offset=6\n"
                       "Optiarc_DVD_RW_AD-7740H.offset=48\n"
                       "optiarc_dvd_rw_ad-7740h.max-read=8\n";
    CHECK(named_drive_settings(text, "Optiarc_DVD_RW_AD-7740H", &d, &err) ==
          MADRIP_OK);
    CHECK(d.has_offset && d.offset == 48 && d.max_read == 8);
    CHECK(named_drive_settings(text, "Some_Drive", &d, &err) == MADRIP_OK);
    CHECK(d.has_offset && d.offset == 6 && d.max_read == 0);
    CHECK(named_drive_settings(text, "Other", &d, &err) == MADRIP_OK);
    CHECK(!d.has_offset && d.max_read == 0);
    CHECK(named_drive_settings(NULL, "Other", &d, &err) == MADRIP_OK);

    /* The last of a key wins; max-read's range is the drive's to check. */
    CHECK(named_drive_settings("D.offset=1\nD.offset=-2\nD.max-read=999", "D",
                               &d, &err) == MADRIP_OK);
    CHECK(d.offset == -2 && d.max_read == 999);

    /* What is not a drive's, or not a number in range. */
    static const char *const bad[] = {"D.speed=4",     "D.offset=auto",
                                      "D.offset=5881", "D.offset=-5881",
                                      "D.max-read=0",  "D.max-read=8x"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        CHECK(named_drive_settings(bad[i], "D", &d, &err) ==
              MADRIP_ERR_INVALID_ARGUMENT);
        CHECK(strncmp(err.message, "drive_options D.", 16) == 0);
    }
    CHECK(named_drive_settings("D.offset=-5880\nD.offset=5880", "D", &d,
                               &err) == MADRIP_OK);
}

int main(void)
{
    test_apply();
    test_drive();
    if (failures) {
        fprintf(stderr, "%d checks failed\n", failures);
        return 1;
    }
    return 0;
}
