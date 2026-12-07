/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/**
 * @file report.h
 * What madrip's programs say of a rip as it goes, in the same words: the
 * command line prints it, the window shows it in its log.
 */

#ifndef MADRIP_APP_REPORT_H
#define MADRIP_APP_REPORT_H

#include <stdbool.h>

#include <madrip/rip.h>
#include <madrip-app/config.h>
#include <madrip-app/export.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * A track ripped, reported: its first line "Track 03: 13530 sectors, ok",
 * then indented lines for its checksums, how it was read, its
 * ReplayGain (if @p replaygain: it was measured), what AccurateRip and
 * the CTDB said, and whether it is verified; a data track's mode, sectors
 * and EDC.  Each line ends in '\n'.  madrip_app_free() frees it; NULL
 * when out of memory.
 */
MADRIP_APP_API char *madrip_app_report_track(const madrip_rip_track *track,
                                             bool replaygain);

#ifdef __cplusplus
}
#endif

#endif
