/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/* Where there is no way to hear of discs: a system other than Linux,
 * macOS and Windows.  madrip_watch_new() finds no method available, and
 * never starts one. */

#include "internal.h"
#include "watch_private.h"

madrip_status madrip_watch_start(madrip_watch *w, madrip_watch_method method,
                                 madrip_error *err)
{
    (void)method; /* the one this system has: madrip_watch_new() asks */
    (void)w;
    return madrip_fail(err, MADRIP_ERR_UNSUPPORTED, MADRIP_E_WATCH_UNAVAILABLE,
                       N_("not on this system, or in this build"));
}

void madrip_watch_stop(madrip_watch *w)
{
    (void)w;
}
