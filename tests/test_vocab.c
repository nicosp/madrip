/* This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Tag values against MusicBrainz's vocabulary. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <madrip/madrip.h>

static int failures;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__,   \
                    #cond);                                                    \
            failures++;                                                        \
        }                                                                      \
    } while (0)

/* @value for @key is taken, spelt @spelt. */
static void good(const char *key, const char *value, const char *spelt)
{
    char out[128];
    madrip_error err;
    madrip_status st = madrip_vocab_check(key, value, out, sizeof(out), &err);
    if (st != MADRIP_OK || strcmp(out, spelt) != 0) {
        fprintf(stderr, "%s=%s: %s, \"%s\" (wanted \"%s\")\n", key, value,
                st == MADRIP_OK ? "ok" : err.message,
                st == MADRIP_OK ? out : "", spelt);
        failures++;
    }
}

static void bad(const char *key, const char *value)
{
    madrip_error err;
    if (madrip_vocab_check(key, value, NULL, 0, &err) !=
        MADRIP_ERR_INVALID_ARGUMENT) {
        fprintf(stderr, "%s=%s: taken\n", key, value);
        failures++;
    }
}

int main(void)
{
    good("GENRE", "Hip Hop", "hip hop");
    good("genre", "drum and bass", "drum and bass");
    good("GENRE", "R&B", "r&b");
    good("GENRE", "", ""); /* taken out */
    bad("GENRE", "Rap");
    bad("GENRE", "rockk");
    good("RELEASECOUNTRY", "gb", "GB");
    good("RELEASECOUNTRY", "XW", "XW");
    good("RELEASECOUNTRY", "xe", "XE");
    bad("RELEASECOUNTRY", "UK");
    good("RELEASESTATUS", "Official", "official");
    good("RELEASESTATUS", "Pseudo-Release", "pseudo-release");
    bad("RELEASESTATUS", "unofficial");
    good("RELEASETYPE", "EP", "ep");
    good("RELEASETYPE", "Mixtape/Street", "mixtape/street");
    bad("RELEASETYPE", "lp");
    good("LANGUAGE", "ENG", "eng");
    bad("LANGUAGE", "en");
    good("SCRIPT", "latn", "Latn");
    bad("SCRIPT", "Latin");
    good("DATE", "1999", "1999");
    good("DATE", "1999-12", "1999-12");
    good("DATE", "2000-02-29", "2000-02-29");
    bad("DATE", "1900-02-29");
    bad("DATE", "1999-13");
    bad("DATE", "99");
    bad("DATE", "1999/12/01");
    good("ORIGINALYEAR", "1975", "1975");
    bad("ORIGINALYEAR", "1975-01");
    good("ISRC", "gb-abc-01-00001", "GBABC0100001");
    good("ISRC", "USRC17607839", "USRC17607839");
    bad("ISRC", "US-RC1-76-0783");
    bad("ISRC", "12RC17607839");
    good("MUSICBRAINZ_ALBUMID", "0D3E9E4A-1B2C-4D5E-8F90-123456789ABC",
         "0d3e9e4a-1b2c-4d5e-8f90-123456789abc");
    bad("MUSICBRAINZ_TRACKID", "not-an-id");
    good("TITLE", "Anything At All", "Anything At All");
    good("MEDIA", "Enhanced CD", "Enhanced CD"); /* no vocabulary here */

    /* The lists, for completion: sorted, as the checks search them. */
    const char *const *values = NULL;
    size_t n = madrip_vocab_get("GENRE", &values);
    CHECK(n > 2000 && values);
    for (size_t i = 1; values && i < n; i++)
        CHECK(strcmp(values[i - 1], values[i]) < 0);
    CHECK(madrip_vocab_get("TITLE", &values) == 0 && !values);
    CHECK(madrip_vocab_get("RELEASESTATUS", NULL) == 7);

    /* Too small a buffer. */
    char small[4];
    madrip_error err;
    CHECK(madrip_vocab_check("GENRE", "rock", small, sizeof(small), &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);

    if (failures)
        fprintf(stderr, "%d failures\n", failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
