/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * madrip's rip logs, as madrip verify and repair read them: the parser is
 * the library's own (lib/src/ripfiles.c), so this links its objects.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "internal.h"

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

#define CHECK_OK(call, err)                                                    \
    do {                                                                       \
        madrip_status st_ = (call);                                            \
        if (st_ != MADRIP_OK) {                                                \
            fprintf(stderr, "%s:%d: %s: %s (%s)\n", __FILE__, __LINE__, #call, \
                    madrip_status_string(st_), (err).message);                 \
            failures++;                                                        \
        }                                                                      \
    } while (0)

#define CHECK_NEW(var, call, err)                                              \
    do {                                                                       \
        if (!((var) = (call))) {                                               \
            fprintf(stderr, "%s:%d: %s: %s\n", __FILE__, __LINE__, #call,      \
                    (err).message);                                            \
            failures++;                                                        \
        }                                                                      \
    } while (0)

/* madrip's rip log, of the real Enhanced CD's layout: its TOC, a track's
 * CRC32, one de-emphasised; another ripper's log refused. */
static void test_rip_logs(void)
{
    const char *text =
        "madrip 0.1.0, rip log, 2026-11-30 18:06:59 UTC\n\n"
        "Track   Start  Length  Duration  Pregap    Type   ISRC\n"
        "    1       0   13530  03:00.30  00:02.00  audio  \n"
        "    2   13530  229141  50:55.16  00:02.00  audio  \n"
        "    3  242671   12655  02:48.55  00:00.02  audio  GBARL9900128\n"
        "    4  266726   60648  13:28.48  ?         data   \n"
        "Lead-out 327374\n\n"
        "Track 01\n  File:         01.flac\n  CRC32:        29886475\n"
        "  AccurateRip:  v1 A9D10D29, v2 4C4F9E42\n\n"
        "Track 02\n  CRC32:        E5BD5D16\n"
        "  Emphasis:     pre-emphasis, in the TOC; de-emphasised as "
        "written\n\n"
        "Track 04\n  CRC32:        12345678\n\n"
        "Result:       3 of 3 tracks read exactly\n";
    madrip_rip_log *log = NULL;
    madrip_error err;
    CHECK_NEW(log, madrip_log_parse(text, strlen(text), &err), err);
    if (!log)
        return;
    CHECK(log->has_toc && log->toc.track_count == 4 &&
          log->toc.first_track == 1 && log->toc.leadout == 327374);
    /* Track 1's counts the two seconds before sector 0. */
    CHECK(log->toc.tracks[0].pregap == 0);
    CHECK(log->toc.tracks[1].pregap == 13530 - 150);
    CHECK(log->toc.tracks[2].start == 242671 &&
          log->toc.tracks[2].length == 12655 && log->toc.tracks[2].audio);
    CHECK(!log->toc.tracks[3].audio && log->toc.tracks[3].pregap == 266726);
    CHECK(log->tracks[1].has_crc && log->tracks[1].crc32 == 0x29886475 &&
          !log->tracks[1].deemphasized);
    CHECK(log->tracks[2].has_crc && log->tracks[2].deemphasized);
    CHECK(!log->tracks[3].has_crc);
    madrip_disc_ids ids;
    CHECK_OK(madrip_disc_ids_compute(&log->toc, &ids, &err), err);
    CHECK(ids.audio_tracks == 3);
    char toc[MADRIP_CTDB_TOC_SIZE];
    CHECK_OK(madrip_ctdb_toc(&log->toc, toc, sizeof(toc), &err), err);
    CHECK(strcmp(toc, "0:13530:242671:-266726:327374") == 0);

    const char *eac = "Exact Audio Copy V1.6 from 23. October 2020\r\n";
    free(log);
    CHECK(!madrip_log_parse(eac, strlen(eac), &err) &&
          err.status == MADRIP_ERR_PARSE);
}

int main(void)
{
    test_rip_logs();
    if (failures)
        fprintf(stderr, "%d failures\n", failures);
    return failures ? 1 : 0;
}
