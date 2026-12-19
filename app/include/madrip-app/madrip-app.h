/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/**
 * @file madrip-app.h
 * libmadrip-app: what madrip's own programs share (the command line and
 * the window), over libmadrip: the configuration file and the settings a
 * rip takes from it.  libmadrip itself stays free of them, for programs
 * that keep their settings their own way.
 *
 * It is madrip's, not a library for any ripper: the file it finds is
 * madrip's own (~/.config/madrip/madrip.conf and the system's, by
 * madrip_config_find()), its schema is madrip's options, [cli] and [gui]
 * included, and a program cannot add keys of its own (they are unknown,
 * and warned of).  Another program keeps its settings its own way and
 * fills madrip_rip_options itself.  What does not depend on madrip's
 * settings serves any program: madrip_settings made from a file of its
 * own (madrip_settings_options.path), the after-rip command (after.h)
 * and the track report (report.h).  It keeps its ABI as libmadrip does.
 */

#ifndef MADRIP_APP_H
#define MADRIP_APP_H

#include <madrip/madrip.h>
#include <madrip-app/export.h>
#include <madrip-app/app.h>
#include <madrip-app/after.h>
#include <madrip-app/codes.h>
#include <madrip-app/config.h>
#include <madrip-app/report.h>
#include <madrip-app/settings.h>

#endif
