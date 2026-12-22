/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The CTDB's entries, as madrip repair needs them (ctdb.c).
 */

#ifndef MADRIP_CTDB_PRIVATE_H
#define MADRIP_CTDB_PRIVATE_H

#include <stdbool.h>
#include <stdint.h>

#include "internal.h"

#include <madrip/ctdb.h>
#include <madrip/core.h>

#define CTDB_MAX_NPAR 16
#define CTDB_STRIDE_SAMPLES 5880
/* The most entries taken of an answer, and rips of one: more than any
 * disc has. */
#define CTDB_MAX_ENTRIES 1000
#define CTDB_MAX_CONFIDENCE 1000000

typedef struct ctdb_entry {
    int32_t confidence;
    size_t tracks;
    uint32_t crcs[MADRIP_MAX_TRACKS];
    /* For repair, where the entry has them (0 or empty if not). */
    uint32_t id;
    bool has_crc32;
    uint32_t crc32;         /* the disc's window's */
    uint32_t stride;        /* samples: 5880 */
    /* Syndromes a column, as the entry says: its parity file's layout,
     * which decoding reads. */
    uint32_t npar;
    /* Column 0's syndromes the lookup gave (syndrome[]): what placing a
     * rip against the entry uses.  Normally npar of them. */
    int syndromes;
    uint16_t syndrome[CTDB_MAX_NPAR];
    char parity_url[256];   /* its parity (syndromes) file, if it has one */
    char toc[MADRIP_CTDB_TOC_SIZE]; /* its TOC, as the CTDB writes them */
    /* Its audio's length, from its first audio track's start to the
     * audio's end, in sectors: 0 if its TOC is not known. */
    int32_t audio_sectors;
} ctdb_entry;

/* @needle in the @size bytes at @hay, or NULL. */
const char *ctdb_find(const char *hay, size_t size, const char *needle);
/* The value of attribute @name in an element's opening tag, from @p (past
 * its name) to @end (its '>'), or NULL; its length in *len.  Entities are
 * left as they are. */
const char *ctdb_attribute(const char *p, const char *end, const char *name,
                           size_t *len);

const ctdb_entry *ctdb_entry_at(const madrip_ctdb *db, size_t i);

/* madrip_ctdb_fetch(), with the CTDB's fuzzy lookup: entries of other
 * TOCs too, near enough to it (other pressings, a disc submitted without
 * its data track...). */
madrip_ctdb *ctdb_fetch_fuzzy(madrip_ctx *ctx, const madrip_toc *toc,
                              const char *server, madrip_cancel_cb cancel,
                              void *opaque, madrip_error *err);

/* The URL of the entry's parity file into @url, of @size: under
 * @parity_server if one is given, else under MADRIP_CTDB_PARITY_SERVER for
 * what is at p.cuetools.net, else where the entry says (one starting with
 * / is @server's), but not over http if @server is asked over https. */
madrip_status ctdb_parity_url(const ctdb_entry *e, const char *server,
                              const char *parity_server, char *url, size_t size,
                              madrip_error *err);

/* The entry's syndromes for every column, x * 11760 + y, from its parity
 * file, at ctdb_parity_url().  The caller frees *syndromes. */
madrip_status ctdb_fetch_parity(madrip_ctx *ctx, const ctdb_entry *e,
                                const char *server, const char *parity_server,
                                madrip_cancel_cb cancel, void *opaque,
                                uint16_t **syndromes, madrip_error *err);

#endif
