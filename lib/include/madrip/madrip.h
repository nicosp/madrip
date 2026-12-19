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

/**
 * @file madrip.h
 * libmadrip: reading audio CDs exactly.  This header includes the whole
 * library; each module's own header (madrip/rip.h, madrip/encode.h...)
 * can be included alone too.
 *
 * Conventions:
 * - Everything starts from a context, madrip_ctx: drives, metadata
 *   providers and network lookups are made from one and keep using it.
 *   It holds what the library keeps between calls (the log handler, the
 *   HTTP connection pool, caches); the library has no global state of its
 *   own.  Contexts are independent of each other.
 * - Every function that can fail returns a madrip_status and, when @c err
 *   is not NULL, fills it in with a message saying what failed.
 * - A context may be used from several threads at once.  Distinct
 *   handles (drives, providers, writers) may be too; one handle must not
 *   be used from two threads at the same time.
 * - Operations block.  Long ones take a progress callback, which runs on
 *   the calling thread and can cancel them.  A GUI runs them on a worker
 *   thread.
 * - Positions and lengths are in sectors (1/75 s, 588 stereo frames),
 *   counted as logical sector numbers (LSN): the first sector after the
 *   lead-in, the 00:02:00 MSF of track 1 on most discs, is 0.
 */

#ifndef MADRIP_H
#define MADRIP_H

#include <madrip/core.h>
#include <madrip/tags.h>
#include <madrip/encode.h>
#include <madrip/codec.h>
#include <madrip/analysis.h>
#include <madrip/metadata.h>
#include <madrip/accuraterip.h>
#include <madrip/ctdb.h>
#include <madrip/template.h>
#include <madrip/report.h>
#include <madrip/rip.h>
#include <madrip/verify.h>
#include <madrip/repair.h>
#include <madrip/vocab.h>
#include <madrip/watch.h>

#endif
