/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/* Where there is no way to hear of discs: a system other than Linux,
 * macOS and Windows, or Linux built without udev. */

#include "internal.h"
#include "watch_private.h"

madrip_status madrip_watch_start(madrip_watch *w, madrip_error *err)
{
    (void)w;
#ifdef __linux__
    return madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                            "madrip was built without udev: discs put in "
                            "cannot be noticed");
#else
    return madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                            "this system cannot tell madrip of discs put "
                            "in");
#endif
}

void madrip_watch_stop(madrip_watch *w)
{
    (void)w;
}
