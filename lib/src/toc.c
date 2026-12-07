/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <string.h>

#include <cdio/memory.h>

#include "internal.h"
#include <madrip/core.h>

/* The first session's lead-out (6750 sectors) and the second session's
 * lead-in (4500) and pregap (150) on an Enhanced CD. */
#define CD_EXTRA_GAP 11400

/* Copy an MCN (13 digits) or ISRC (12 letters and digits) that libcdio
 * returned, if it is one.  Drives report a missing code as zeros or as an
 * empty string, and some return garbage. */
static void copy_code(const madrip_drive *drive, const char *what, int track,
                      char *dst, size_t len, bool letters, char *src)
{
    dst[0] = '\0';
    if (!src)
        return;
    bool valid = strlen(src) == len, all_zero = true;
    for (size_t i = 0; valid && i < len; i++) {
        char c = src[i];
        bool digit = c >= '0' && c <= '9';
        bool letter = c >= 'A' && c <= 'Z';
        valid = digit || (letters && letter);
        all_zero = all_zero && c == '0';
    }
    if (valid && !all_zero) {
        memcpy(dst, src, len + 1);
    } else if (src[0] && !all_zero) {
        if (track)
            madrip_log(drive->ctx, MADRIP_LOG_INFO,
                       "%s: track %d: ignoring the %s "
                       "\"%s\", which is not one", drive->device, track, what,
                       src);
        else
            madrip_log(drive->ctx, MADRIP_LOG_INFO,
                       "%s: ignoring the %s \"%s\", which "
                       "is not one", drive->device, what, src);
    }
    cdio_free(src);
}

static madrip_status read_toc_in(madrip_drive *drive, madrip_toc *toc,
                                 madrip_error *err)
{
    if (!drive || !toc)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no drive or no place for the TOC");
    memset(toc, 0, sizeof(*toc));

    track_t first = cdio_get_first_track_num(drive->cdio);
    track_t count = cdio_get_num_tracks(drive->cdio);
    if (first == CDIO_INVALID_TRACK || count == CDIO_INVALID_TRACK ||
        count == 0)
        return madrip_set_error(err, MADRIP_ERR_NO_DISC,
                                "%s: no disc, or no table of contents",
                                drive->device);
    if (first < 1 || first + count - 1 > MADRIP_MAX_TRACKS)
        return madrip_set_error(err, MADRIP_ERR_NO_DISC,
                                "%s: invalid tracks %d to %d", drive->device,
                                first, first + count - 1);

    lsn_t leadout = cdio_get_track_lsn(drive->cdio, CDIO_CDROM_LEADOUT_TRACK);
    if (leadout == CDIO_INVALID_LSN)
        return madrip_set_error(err, MADRIP_ERR_NO_DISC,
                                "%s: no lead-out in the table of contents",
                                drive->device);

    toc->first_track = first;
    toc->track_count = count;
    toc->leadout = leadout;

    for (int i = 0; i < count; i++) {
        track_t t = (track_t)(first + i);
        madrip_track *track = &toc->tracks[i];
        lsn_t start = cdio_get_track_lsn(drive->cdio, t);
        if (start == CDIO_INVALID_LSN)
            return madrip_set_error(err, MADRIP_ERR_NO_DISC,
                                    "%s: track %d has no start",
                                    drive->device, t);
        track->number = t;
        track->start = start;
        track->audio = cdio_get_track_format(drive->cdio, t) ==
                       TRACK_FORMAT_AUDIO;
        track->preemphasis = cdio_get_track_preemphasis(drive->cdio, t) ==
                             CDIO_TRACK_FLAG_TRUE;
        track->copy_permitted = cdio_get_track_copy_permit(drive->cdio, t) ==
                                CDIO_TRACK_FLAG_TRUE;
        int channels = cdio_get_track_channels(drive->cdio, t);
        track->channels = channels > 0 ? channels : 2;
        if (track->audio)
            copy_code(drive, "ISRC", t, track->isrc, 12, true,
                      cdio_get_track_isrc(drive->cdio, t));
        /* An image says where its pregaps are; a drive is asked by
         * madrip_read_pregaps(). */
        track->pregap = -1;
        if (drive->is_image) {
            lsn_t pregap = cdio_get_track_pregap_lsn(drive->cdio, t);
            track->pregap = pregap != CDIO_INVALID_LSN && pregap <= start
                                ? pregap
                                : start;
        }
    }

    for (int i = 0; i < count; i++) {
        madrip_track *track = &toc->tracks[i];
        int32_t end = i + 1 < count ? toc->tracks[i + 1].start : leadout;
        /* A disc image's data track follows the audio directly: the gap
         * exists only on the disc. */
        if (!drive->is_image && track->audio && i + 1 < count &&
            !toc->tracks[i + 1].audio && end - track->start > CD_EXTRA_GAP)
            end -= CD_EXTRA_GAP;
        if (end <= track->start)
            return madrip_set_error(err, MADRIP_ERR_NO_DISC,
                                    "%s: track %d ends before it starts",
                                    drive->device, track->number);
        track->length = end - track->start;
    }

    copy_code(drive, "MCN", 0, toc->mcn, 13, false,
              cdio_get_mcn(drive->cdio));

    madrip_clear_error(err);
    return MADRIP_OK;
}

madrip_status madrip_read_toc(madrip_drive *drive, madrip_toc *toc,
                              madrip_error *err)
{
    madrip_ctx *saved = madrip_use_ctx(drive ? drive->ctx : NULL);
    madrip_status ret = read_toc_in(drive, toc, err);
    madrip_restore_ctx(saved);
    return ret;
}

const madrip_track *madrip_toc_track(const madrip_toc *toc, int number)
{
    if (!toc || number < toc->first_track ||
        number >= toc->first_track + toc->track_count)
        return NULL;
    return &toc->tracks[number - toc->first_track];
}
