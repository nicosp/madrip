/* This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Data tracks: raw sectors, or their user data as an ISO. */
#include "internal.h"

#include <cdio/mmc_ll_cmds.h>
#include <stdlib.h>
#include <string.h>
#include <madrip/core.h>

#define RAW 2352
#define USER 2048
#define CHUNK 16

static const unsigned char sync_pattern[12] = {
    0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};

/* @n raw sectors from @lsn: a drive's READ CD with every header, an
 * image's own bytes. */
static bool read_raw(madrip_drive *d, unsigned char *buf, int32_t lsn,
                     uint32_t n)
{
    if (d->is_image)
        return cdio_read_audio_sectors(d->cdio, buf, lsn, n) == DRIVER_OP_SUCCESS;
    return mmc_read_cd(d->cdio, buf, lsn, 0 /* any type */, false,
                       true /* sync */, 3 /* every header */,
                       true /* user data */, true /* EDC and ECC */,
                       0 /* no C2 */, 0 /* no sub-channel */, RAW,
                       n) == DRIVER_OP_SUCCESS;
}

static bool read_user(madrip_drive *d, unsigned char *buf, int32_t lsn,
                      uint32_t n)
{
    return cdio_read_data_sectors(d->cdio, buf, lsn, USER, n) ==
           DRIVER_OP_SUCCESS;
}

typedef bool (*reader)(madrip_drive *, unsigned char *, int32_t, uint32_t);

/* @n sectors from @lsn, retried one by one when the chunk fails; false
 * with @*bad the first that never read. */
static bool read_retried(madrip_drive *d, reader rd, size_t size,
                         unsigned char *buf, int32_t lsn, uint32_t n,
                         int retries, madrip_data_result *res, int32_t *bad)
{
    if (rd(d, buf, lsn, n))
        return true;
    res->read_errors++;
    for (uint32_t i = 0; i < n; i++) {
        int tries = 0;
        while (!rd(d, buf + i * size, lsn + (int32_t)i, 1)) {
            res->read_errors++;
            if (++tries > retries) {
                *bad = lsn + (int32_t)i;
                return false;
            }
        }
    }
    return true;
}

/* The EDC of CD-ROM sectors: a CRC-32 of polynomial
 * (x^16 + x^15 + x^2 + 1)(x^16 + x^2 + x + 1), least significant bit
 * first, from 0, not inverted (ECMA-130, 14.3). */
static void edc_table(uint32_t table[256])
{
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t e = i;
        for (int k = 0; k < 8; k++)
            e = e >> 1 ^ (e & 1 ? 0xD8018001u : 0);
        table[i] = e;
    }
}

static uint32_t edc(const uint32_t table[256], const unsigned char *p,
                    size_t n)
{
    uint32_t e = 0;
    for (size_t i = 0; i < n; i++)
        e = e >> 8 ^ table[(e ^ p[i]) & 0xFF];
    return e;
}

static int sector_kind(const unsigned char *s);

/* Whether raw sector @s has an EDC (in *has) and matches it. */
static bool edc_ok(const uint32_t table[256], const unsigned char *s,
                   bool *has)
{
    size_t from, to;
    switch (sector_kind(s)) {
    case 1: from = 0, to = 2064; break;   /* Mode 1 */
    case 2: from = 16, to = 2072; break;  /* Mode 2 Form 1 */
    case 3: from = 16, to = 2348; break;  /* Form 2: 0 when it has none */
    default: *has = false; return true;
    }
    uint32_t stored = (uint32_t)s[to] | (uint32_t)s[to + 1] << 8 |
                      (uint32_t)s[to + 2] << 16 | (uint32_t)s[to + 3] << 24;
    *has = stored != 0 || to != 2348;
    return !*has || edc(table, s + from, to - from) == stored;
}

void madrip_edc_init(uint32_t table[256])
{
    edc_table(table);
}

bool madrip_edc_check(const uint32_t table[256], const unsigned char *sector,
                      bool *has)
{
    return edc_ok(table, sector, has);
}

/* What a raw sector is: 0 not data (no sync: audio), 1 Mode 1, 2 Mode 2
 * Form 1, 3 Mode 2 Form 2, -1 Mode 0 or unknown. */
static int sector_kind(const unsigned char *s)
{
    if (memcmp(s, sync_pattern, sizeof(sync_pattern)) != 0)
        return 0;
    switch (s[15] & 3) {
    case 1:
        return 1;
    case 2:
        return s[18] & 0x20 ? 3 : 2; /* the sub-header's Form 2 bit */
    default:
        return -1;
    }
}

/* A sector's user data, from its raw bytes or as the drive reads it. */
static bool user_data(madrip_drive *d, int32_t lsn, unsigned char *out)
{
    unsigned char raw[RAW];
    if (read_raw(d, raw, lsn, 1)) {
        int kind = sector_kind(raw);
        if (kind == 1 || kind == 2) {
            memcpy(out, raw + (kind == 1 ? 16 : 24), USER);
            return true;
        }
    }
    return read_user(d, out, lsn, 1);
}

static uint32_t be32_at(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 |
           (uint32_t)p[2] << 8 | p[3];
}

static bool data_track_hfs_in_track_in(madrip_drive *d, int32_t start,
                                       int32_t length)
{
    /* The map: 512-byte blocks from 1, as many as its first entry says;
     * an Apple_HFS partition's volume header 1024 bytes into it, "BD"
     * (or HFS+'s "H+", "HX"). */
    unsigned char sector[USER];
    int32_t have = -1;
    uint32_t blocks = 1;
    for (uint32_t b = 1; b <= blocks && b < 64; b++) {
        int32_t s = (int32_t)(b / 4);
        if (s != have) {
            if (s >= length || !user_data(d, start + s, sector))
                return false;
            have = s;
        }
        const unsigned char *e = sector + (b % 4) * 512;
        if (e[0] != 'P' || e[1] != 'M')
            return false;
        if (b == 1)
            blocks = be32_at(e + 4);
        if (memcmp(e + 48, "Apple_HFS", 10) != 0)
            continue;
        uint64_t at = (uint64_t)be32_at(e + 8) * 512 + 1024;
        if (at / USER >= (uint64_t)length)
            return false;
        unsigned char v[USER];
        if (!user_data(d, start + (int32_t)(at / USER), v))
            return false;
        const unsigned char *m = v + at % USER;
        return (m[0] == 'B' && m[1] == 'D') ||
               (m[0] == 'H' && (m[1] == '+' || m[1] == 'X'));
    }
    return false;
}

bool madrip_data_track_hfs_in_track(madrip_drive *d, int32_t start,
                                    int32_t length)
{
    madrip_ctx *saved = madrip_use_ctx(d ? d->ctx : NULL);
    bool ret = data_track_hfs_in_track_in(d, start, length);
    madrip_restore_ctx(saved);
    return ret;
}

static bool data_track_has_hfs_in(madrip_drive *d, int32_t start)
{
    /* An Apple driver descriptor ("ER") in its first sector, a partition
     * map ("PM") 512 bytes on: a hybrid's Mac side. */
    unsigned char raw[RAW], user[USER];
    const unsigned char *u = NULL;
    if (read_raw(d, raw, start, 1)) {
        int kind = sector_kind(raw);
        u = kind == 1 ? raw + 16 : kind == 2 ? raw + 24 : NULL;
    }
    if (!u && read_user(d, user, start, 1))
        u = user;
    return u && u[0] == 'E' && u[1] == 'R' && u[512] == 'P' && u[513] == 'M';
}

bool madrip_data_track_has_hfs(madrip_drive *d, int32_t start)
{
    madrip_ctx *saved = madrip_use_ctx(d ? d->ctx : NULL);
    bool ret = data_track_has_hfs_in(d, start);
    madrip_restore_ctx(saved);
    return ret;
}

static madrip_status read_data_track_in(madrip_drive *d, const madrip_toc *toc,
                                        int number,
                                        const madrip_data_options *o,
                                        madrip_data_result *result,
                                        madrip_error *err)
{
    madrip_data_mode mode = o->mode;
    int max_retries = o->max_retries;
    madrip_data_sink sink = o->sink;
    void *sink_data = o->sink_data;
    madrip_data_result res = {0};
    res.size = sizeof(res);
    const madrip_track *t = toc ? madrip_toc_track(toc, number) : NULL;
    if (mode == MADRIP_DATA_DIRECTORY)
        mode = MADRIP_DATA_ISO; /* the files come from the ISO */
    if (!d || !t || !sink || (mode != MADRIP_DATA_RAW && mode != MADRIP_DATA_ISO))
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no drive, track %d, sink or mode", number);
    if (t->audio)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "track %d is audio", number);
    int retries = max_retries > 0 ? max_retries : 20;

    /* To the next track's pregap, which is the next track's, or the
     * lead-out. */
    int32_t end = toc->leadout;
    for (int i = 0; i + 1 < toc->track_count; i++)
        if (toc->tracks[i].number == number) {
            const madrip_track *next = &toc->tracks[i + 1];
            end = next->pregap >= 0 && next->pregap < next->start
                      ? next->pregap
                      : next->start;
        }
    res.start = t->start;
    res.length = end - t->start;
    if (res.length <= 0)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "track %d has no sectors", number);

    const int32_t chunk = madrip_drive_chunk(d, CHUNK, RAW);
    unsigned char *buf = malloc((size_t)chunk * RAW);
    unsigned char *out = malloc((size_t)chunk * RAW);
    if (!buf || !out) {
        free(buf);
        free(out);
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    }

    /* Raw, where the drive or image gives it; an ISO from plain reads
     * where not. */
    madrip_status st = MADRIP_OK;
    int32_t bad = -1;
    bool raw = read_raw(d, buf, t->start, 1) && sector_kind(buf) > 0;
    if (!raw && mode == MADRIP_DATA_RAW) {
        st = madrip_set_error(err, MADRIP_ERR_READ,
                              "track %d: its raw sectors cannot be read%s; "
                              "it can be kept as an ISO",
                              number, d->is_image ? " (the image keeps "
                                                    "only the user data)"
                                                  : "");
        goto done;
    }
    res.cooked = !raw;
    res.mode = raw ? (sector_kind(buf) == 1 ? 1 : 2)
                   : cdio_get_track_format(d->cdio, (track_t)number) ==
                             TRACK_FORMAT_DATA
                         ? 1
                         : cdio_get_track_format(d->cdio, (track_t)number) ==
                                   TRACK_FORMAT_XA
                               ? 2
                               : 0;

    uint32_t table[256];
    edc_table(table);

    /* With plain reads, the last sectors may not read: run-out, which
     * is no user data. */
    const int32_t run_out = 2;
    bool stop = false;
    for (int32_t lsn = t->start; lsn < end && !stop && st == MADRIP_OK;) {
        uint32_t n = (uint32_t)(end - lsn < chunk ? end - lsn : chunk);
        if (!read_retried(d, raw ? read_raw : read_user, raw ? RAW : USER,
                          buf, lsn, n, retries, &res, &bad)) {
            if (!raw && bad >= end - run_out) {
                /* Every sector from it on: none reads. */
                n = (uint32_t)(bad - lsn);
                res.left_out = end - bad;
                stop = true;
            } else {
                st = madrip_set_error(err, MADRIP_ERR_READ,
                                      "track %d: sector %ld cannot be read",
                                      number, (long)bad);
                break;
            }
        }
        /* Each raw sector's EDC: one that does not match is read again,
         * as a read error is. */
        for (uint32_t i = 0; raw && i < n; i++) {
            unsigned char *s = buf + (size_t)i * RAW;
            bool has;
            bool ok = edc_ok(table, s, &has);
            for (int tries = 0; !ok && tries < retries; tries++) {
                res.read_errors++;
                if (read_raw(d, s, lsn + (int32_t)i, 1))
                    ok = edc_ok(table, s, &has);
            }
            res.edc_checked += has;
            res.edc_errors += !ok;
        }
        size_t size = 0;
        if (raw && mode == MADRIP_DATA_ISO) {
            for (uint32_t i = 0; i < n; i++) {
                const unsigned char *s = buf + (size_t)i * RAW;
                int kind = sector_kind(s);
                if (kind == 1 || kind == 2) {
                    if (res.left_out) {
                        st = madrip_set_error(
                            err, MADRIP_ERR_READ,
                            "track %d: sector %ld is user data after "
                            "sectors that are not",
                            number, (long)(lsn + (int32_t)i));
                        break;
                    }
                    memcpy(out + size, s + (kind == 1 ? 16 : 24), USER);
                    size += USER;
                } else {
                    /* Form 2, audio or Mode 0: run-out at the end, an
                     * error before. */
                    res.left_out++;
                }
            }
            if (st == MADRIP_OK && res.left_out &&
                lsn + (int32_t)n == end && res.left_out > run_out)
                st = madrip_set_error(err, MADRIP_ERR_READ,
                                      "track %d: its last %d sectors are "
                                      "not user data (Mode 2 Form 2?); it "
                                      "can be kept raw",
                                      number, res.left_out);
        } else {
            size = (size_t)n * (raw ? RAW : USER);
            memcpy(out, buf, size);
        }
        if (st != MADRIP_OK)
            break;
        if (size) {
            res.crc32 = madrip_crc32(res.crc32, out, size);
            res.sectors += (int32_t)(size / (mode == MADRIP_DATA_RAW ? RAW
                                                                     : USER));
            st = sink(sink_data, out, size, err);
        }
        lsn += (int32_t)n;
        if (st == MADRIP_OK && o->progress)
            o->progress(o->progress_data, lsn - t->start, res.length);
        if (st == MADRIP_OK && o->cancel && o->cancel(o->cancel_data))
            st = madrip_set_error(err, MADRIP_ERR_CANCELLED, "cancelled");
    }

done:
    free(buf);
    free(out);
    if (result)
        *result = res;
    if (st == MADRIP_OK)
        madrip_clear_error(err);
    return st;
}

void madrip_data_options_init_sized(madrip_data_options *options, size_t size)
{
    if (!options || size < sizeof(options->size))
        return;
    memset(options, 0, size);
    options->size = size;
    MADRIP_SET_DEFAULT(options, mode, MADRIP_DATA_RAW);
}

/* The first version's fields: all of them. */
#define DATA_OPTIONS_FIRST MADRIP_FIELD_END(madrip_data_options, cancel_data)

madrip_status madrip_read_data_track_into(madrip_drive *d,
                                          const madrip_toc *toc, int number,
                                          const madrip_data_options *options,
                                          madrip_data_result *result,
                                          madrip_error *err)
{
    madrip_data_options o;
    madrip_data_options_init(&o);
    if (!madrip_sized_in(&o, sizeof(o), options, DATA_OPTIONS_FIRST))
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no data options, or of a size madrip does "
                                "not know");
    madrip_ctx *saved = madrip_use_ctx(d ? d->ctx : NULL);
    madrip_status ret = read_data_track_in(d, toc, number, &o, result, err);
    madrip_restore_ctx(saved);
    return ret;
}

madrip_status madrip_read_data_track(madrip_drive *d, const madrip_toc *toc,
                                     int number,
                                     const madrip_data_options *options,
                                     madrip_data_result **result,
                                     madrip_error *err)
{
    madrip_data_result *res = NULL;
    if (result) {
        *result = NULL;
        if (!(res = malloc(sizeof(*res))))
            return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    }
    madrip_status st =
        madrip_read_data_track_into(d, toc, number, options, res, err);
    if (st == MADRIP_OK && result)
        *result = res;
    else
        free(res);
    return st;
}
