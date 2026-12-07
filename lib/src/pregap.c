/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Pregaps, from the Q sub-channel, read with libcdio's
 * cdio_read_audio_sectors_sub(): raw P-W if the drive gives it, else Q
 * formatted by the drive.
 *
 * A Q frame (ADR 1, the position) is 12 bytes: control and ADR, the
 * track number and index in BCD, the time within the track (counting down
 * to 0 at INDEX 01 in a pregap), a zero, the time on the disc, and a
 * CRC-16 (CCITT, stored inverted).  In raw P-W, Q is bit 6 of each of the
 * 96 bytes.
 */

#include <stdlib.h>
#include <string.h>


#include "internal.h"
#include <madrip/core.h>

#define LEADIN 150
#define RAW_SUB 96
#define Q_SUB 16

typedef struct qframe {
    int control; /* bit 0: pre-emphasis */
    int adr;
    int track;  /* TNO, 0xAA in the lead-out */
    int index;
    int32_t rel; /* frames */
    int32_t abs; /* frames from the start of the lead-in */
} qframe;

static int bcd(uint8_t x)
{
    return (x >> 4) > 9 || (x & 15) > 9 ? -1 : 10 * (x >> 4) + (x & 15);
}

static uint16_t crc16(const uint8_t *p, size_t n)
{
    uint16_t crc = 0;
    for (size_t i = 0; i < n; i++) {
        crc = (uint16_t)(crc ^ (uint16_t)(p[i] << 8));
        for (int k = 0; k < 8; k++)
            crc = (uint16_t)(crc & 0x8000 ? (crc << 1) ^ 0x1021 : crc << 1);
    }
    return crc;
}

static int32_t msf(const uint8_t *p)
{
    int m = bcd(p[0]), s = bcd(p[1]), f = bcd(p[2]);
    if (m < 0 || s < 0 || s > 59 || f < 0 || f > 74)
        return -1;
    return (m * 60 + s) * 75 + f;
}

/* Decode a position frame, checked by its CRC, or where the drive left the
 * CRC zero, by its time on the disc being the sector's. */
static bool decode(const uint8_t q[12], lsn_t lsn, qframe *out)
{
    uint16_t stored = (uint16_t)(q[10] << 8 | q[11]);
    bool crc_ok = (uint16_t)~crc16(q, 10) == stored;
    out->control = q[0] >> 4;
    out->adr = q[0] & 15;
    if (out->adr != 1)
        return crc_ok; /* an MCN or ISRC frame: no position in it */
    out->track = q[1] == 0xAA ? 0xAA : bcd(q[1]);
    out->index = bcd(q[2]);
    out->rel = msf(q + 3);
    out->abs = msf(q + 7);
    if (out->track < 0 || out->index < 0 || out->rel < 0 || out->abs < 0)
        return false;
    return crc_ok || (stored == 0 && out->abs == lsn + LEADIN);
}

/* Q out of raw P-W: bit 6 of every byte, 8 bytes to one Q byte. */
static void raw_to_q(const uint8_t *pw, uint8_t q[12])
{
    for (int i = 0; i < 12; i++) {
        uint8_t b = 0;
        for (int k = 0; k < 8; k++)
            b = (uint8_t)(b << 1 | ((pw[8 * i + k] >> 6) & 1));
        q[i] = b;
    }
}

/* Read the Q frame of @lsn in @mode; false if it fails or is damaged. */
static bool read_q(madrip_drive *d, madrip_subchannel mode, lsn_t lsn,
                   qframe *out)
{
    uint8_t buf[CDIO_CD_FRAMESIZE_RAW + RAW_SUB];
    uint8_t q[12];
    cdio_read_sub_t sub = mode == MADRIP_SUBCHANNEL_RAW
                              ? CDIO_READ_SUB_PW_RAW
                              : CDIO_READ_SUB_Q;
    if (cdio_read_audio_sectors_sub(d->cdio, buf, lsn, sub, 1) !=
        DRIVER_OP_SUCCESS)
        return false;
    if (mode == MADRIP_SUBCHANNEL_RAW)
        raw_to_q(buf + CDIO_CD_FRAMESIZE_RAW, q);
    else
        memcpy(q, buf + CDIO_CD_FRAMESIZE_RAW, 12);
    return decode(q, lsn, out);
}

/* The position of @lsn: retried when damaged, and when the frame holds an
 * MCN or ISRC instead, read from the sector after and counted back. */
static bool position(madrip_drive *d, lsn_t lsn, int retries, qframe *out)
{
    for (int shift = 0; shift < 3; shift++) {
        for (int i = 0; i <= retries; i++) {
            qframe f;
            if (!read_q(d, d->subchannel, lsn + shift, &f))
                continue;
            if (f.adr != 1)
                break; /* try the next sector */
            if (shift) {
                /* Count back within the track: the relative time runs down
                 * in a pregap (index 0) and up after INDEX 01. */
                if ((f.index == 0 && f.rel + shift > 0) ||
                    (f.index != 0 && f.rel - shift >= 0)) {
                    f.rel = f.index == 0 ? f.rel + shift : f.rel - shift;
                    f.abs -= shift;
                } else {
                    break; /* it crosses into another track or index */
                }
            }
            *out = f;
            return true;
        }
    }
    return false;
}

static madrip_subchannel probe(madrip_drive *d, lsn_t lsn)
{
    static const madrip_subchannel modes[] = {MADRIP_SUBCHANNEL_RAW,
                                              MADRIP_SUBCHANNEL_Q};
    for (size_t m = 0; m < 2; m++) {
        /* A few sectors: one may hold an MCN or ISRC frame. */
        for (lsn_t i = 0; i < 4; i++) {
            qframe f;
            if (read_q(d, modes[m], lsn + i, &f) && f.adr == 1 &&
                f.abs == lsn + i + LEADIN)
                return modes[m];
        }
    }
    return MADRIP_SUBCHANNEL_NONE;
}

/* Is @lsn in track @number's pregap?  -1 if it cannot be told. */
static int in_pregap(madrip_drive *d, lsn_t lsn, int number, int retries)
{
    qframe f;
    if (!position(d, lsn, retries, &f))
        return -1;
    return f.track == number && f.index == 0;
}

/* The same, where a frame the disc itself has damaged is told from its
 * neighbours: the sectors in the pregap run up to INDEX 01, so one after
 * a sector in it is in it too, and one before a sector not in it is not
 * either.  Only sectors in [@lo, @end) are asked. */
static int in_pregap_near(madrip_drive *d, lsn_t lsn, lsn_t lo, lsn_t end,
                          int number, int retries)
{
    int r = in_pregap(d, lsn, number, retries);
    if (r >= 0)
        return r;
    if (lsn - 1 >= lo && in_pregap(d, lsn - 1, number, retries) == 1)
        return 1;
    if (lsn + 1 < end && in_pregap(d, lsn + 1, number, retries) == 0)
        return 0;
    return -1;
}

/* The index of @lsn, in track @number, from its own Q frame: -1 if it
 * cannot be read, or holds an MCN or ISRC (a neighbour's would say the
 * index of @lsn only if no index began between them). */
static int index_at(madrip_drive *d, lsn_t lsn, int number, int retries)
{
    for (int i = 0; i <= retries; i++) {
        qframe f;
        if (!read_q(d, d->subchannel, lsn, &f))
            continue;
        if (f.adr != 1 || f.track != number)
            return -1;
        return f.index;
    }
    return -1;
}

/* Track @t's index points after INDEX 01, in [@t->start, @end): the index
 * of a sector near its end says how many there are (most tracks have
 * none, which that one read tells); each one's start is then halved down
 * to, indexes only rising within a track.  A sector whose frame cannot be
 * read is passed over for the nearest that can. */
static void read_indexes(madrip_drive *d, madrip_track *t, lsn_t end,
                         int retries)
{
    t->index_count = 0;
    lsn_t last = end - 3; /* the frames after it may be the next track's */
    if (last <= t->start)
        return;
    int top = index_at(d, last, t->number, retries);
    if (top <= 1)
        return;
    if (top > MADRIP_MAX_INDEXES + 1)
        top = MADRIP_MAX_INDEXES + 1;
    lsn_t lo = t->start; /* its index is below the one looked for */
    for (int idx = 2; idx <= top; idx++) {
        lsn_t hi = last; /* its index is the one looked for, or above */
        bool lost = false;
        while (hi - lo > 1 && !lost) {
            /* The first readable frame from the middle up, else down. */
            lsn_t mid = lo + (hi - lo) / 2, at = -1;
            int r = -1;
            for (lsn_t k = mid; k < hi && r < 0; k++)
                if ((r = index_at(d, k, t->number, retries)) >= 0)
                    at = k;
            for (lsn_t k = mid - 1; k > lo && r < 0; k--)
                if ((r = index_at(d, k, t->number, retries)) >= 0)
                    at = k;
            if (r < 0)
                lost = true; /* nothing between them can be read */
            else if (r >= idx)
                hi = at;
            else
                lo = at;
        }
        if (lost)
            madrip_log(d->ctx, MADRIP_LOG_WARNING,
                       "%s: track %d: INDEX %02d begins at sector %d to %d, "
                       "the Q sub-channel between unreadable: placed at %d",
                       d->device, t->number, idx, (int)lo + 1, (int)hi,
                       (int)hi);
        t->index_starts[t->index_count++] = hi;
        madrip_log(d->ctx, MADRIP_LOG_INFO, "%s: track %d: INDEX %02d at %d",
                   d->device, t->number, idx, (int)hi);
        lo = hi - 1;
    }
}

madrip_subchannel madrip_drive_subchannel(const madrip_drive *drive)
{
    return drive ? drive->subchannel : MADRIP_SUBCHANNEL_UNKNOWN;
}

static madrip_status read_pregaps_in(madrip_drive *drive, madrip_toc *toc,
                                     const struct madrip_read_options *caller,
                                     madrip_error *err)
{
    madrip_read_options own;
    const madrip_read_options *options =
        caller && madrip_read_options_in(caller, &own) ? &own : NULL;
    if (!drive || !toc || (caller && !options))
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no drive or TOC, or options of a size "
                                "madrip does not know");
    int retries = options && options->max_retries > 0 ? options->max_retries
                                                       : 5;

    const madrip_track *first = NULL;
    for (int i = 0; i < toc->track_count && !first; i++)
        if (toc->tracks[i].audio)
            first = &toc->tracks[i];
    if (!first)
        return madrip_set_error(err, MADRIP_ERR_NO_DISC, "no audio tracks");
    /* An image's TOC has them; but one with the disc's raw sub-channel
     * (a cdrdao image read with it) is read as the disc was. */
    if (drive->subchannel == MADRIP_SUBCHANNEL_UNKNOWN) {
        drive->subchannel = probe(drive, first->start + 16);
        if (drive->is_image && drive->subchannel != MADRIP_SUBCHANNEL_RAW)
            drive->subchannel = MADRIP_SUBCHANNEL_NONE;
    }
    madrip_log(drive->ctx, MADRIP_LOG_INFO, "%s: Q sub-channel: %s",
               drive->device,
               drive->subchannel == MADRIP_SUBCHANNEL_RAW ? "raw P-W"
               : drive->subchannel == MADRIP_SUBCHANNEL_Q  ? "formatted Q"
                                                           : "none");
    if (drive->subchannel == MADRIP_SUBCHANNEL_NONE) {
        madrip_clear_error(err);
        return MADRIP_OK;
    }

    for (int i = 0; i < toc->track_count; i++) {
        madrip_track *t = &toc->tracks[i];
        if (options && options->progress)
            options->progress(options->progress_data, i, toc->track_count);
        if (options && options->cancel && options->cancel(options->cancel_data))
            return madrip_set_error(err, MADRIP_ERR_CANCELLED, "cancelled");
        if (!t->audio)
            continue;
        /* Pre-emphasis the TOC does not flag, the track's own Q frames
         * may: their control field's bit 0. */
        qframe inside;
        if (!t->preemphasis && t->length > 32 &&
            position(drive, t->start + 16, retries, &inside) &&
            inside.track == t->number && (inside.control & 1)) {
            t->preemphasis = true;
            t->preemphasis_in_q = true;
            madrip_log(drive->ctx, MADRIP_LOG_INFO,
                       "%s: track %d: pre-emphasis, in the Q sub-channel",
                       drive->device, t->number);
        }
        if (i == 0) {
            /* Audio before track 1's INDEX 01 is its pregap: a hidden
             * track.  At LSN 0 the disc starts. */
            t->pregap = 0;
            continue;
        }
        const madrip_track *prev = &toc->tracks[i - 1];
        if (!prev->audio)
            continue; /* after a data track, audio reads cannot tell */

        /* The pregap, if any, ends at the sector before INDEX 01. */
        lsn_t lo = prev->start, end = t->start;
        int last = in_pregap_near(drive, end - 1, lo, end, t->number,
                                  retries);
        if (last < 0) {
            madrip_log(drive->ctx, MADRIP_LOG_WARNING,
                       "%s: track %d: cannot read the Q sub-channel before "
                       "it", drive->device, t->number);
            continue;
        }
        if (!last) {
            t->pregap = t->start;
            continue;
        }

        /* Step back 1, 2, 4... sectors until out of it (most pregaps are a
         * few frames or two seconds), then halve the gap: hi is in the
         * pregap, lo is not. */
        lsn_t hi = end - 1;
        bool lost = false;
        for (lsn_t step = 1;; step *= 2) {
            lsn_t probe = hi - step;
            if (probe <= lo)
                break; /* the pregap may reach back to lo */
            int r = in_pregap_near(drive, probe, lo, end, t->number, retries);
            if (r < 0) {
                lost = true;
                break;
            }
            if (!r) {
                lo = probe;
                break;
            }
            hi = probe;
        }
        while (!lost && hi - lo > 1) {
            lsn_t mid = lo + (hi - lo) / 2;
            int r = in_pregap_near(drive, mid, lo, end, t->number, retries);
            if (r < 0)
                lost = true;
            else if (r)
                hi = mid;
            else
                lo = mid;
        }
        if (lost)
            madrip_log(drive->ctx, MADRIP_LOG_WARNING,
                       "%s: track %d: the Q sub-channel is unreadable "
                       "around its pregap", drive->device, t->number);
        else
            t->pregap = hi;
    }

    /* Index points after INDEX 01: each audio track's, up to the next
     * one's pregap, or its INDEX 01, or the audio's end. */
    for (int i = 0; i < toc->track_count; i++) {
        madrip_track *t = &toc->tracks[i];
        if (!t->audio)
            continue;
        if (options && options->progress)
            options->progress(options->progress_data, i, toc->track_count);
        if (options && options->cancel && options->cancel(options->cancel_data))
            return madrip_set_error(err, MADRIP_ERR_CANCELLED, "cancelled");
        lsn_t end = t->start + t->length;
        if (i + 1 < toc->track_count) {
            const madrip_track *next = &toc->tracks[i + 1];
            if (next->audio && next->pregap > t->start &&
                next->pregap < next->start)
                end = next->pregap;
            else if (!next->audio && next->start - 11400 > t->start)
                end = next->start - 11400; /* an Enhanced CD's session gap */
        }
        read_indexes(drive, t, end, retries);
    }
    madrip_clear_error(err);
    return MADRIP_OK;
}

madrip_status madrip_read_pregaps(madrip_drive *drive, madrip_toc *toc,
                                  const struct madrip_read_options *caller,
                                  madrip_error *err)
{
    madrip_ctx *saved = madrip_use_ctx(drive ? drive->ctx : NULL);
    madrip_status ret = read_pregaps_in(drive, toc, caller, err);
    madrip_restore_ctx(saved);
    return ret;
}
