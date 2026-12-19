/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <string.h>

#include <cdio/memory.h>

#include "internal.h"
#include <madrip/core.h>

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
                       "\"%s\", which is not one",
                       drive->device, track, what, src);
        else
            madrip_log(drive->ctx, MADRIP_LOG_INFO,
                       "%s: ignoring the %s \"%s\", which "
                       "is not one",
                       drive->device, what, src);
    }
    cdio_free(src);
}

/* The first version's fields, 0.1's: all of them. */
#define TOC_FIRST MADRIP_FIELD_END(madrip_toc, tracks)

void madrip_toc_init_sized(madrip_toc *toc, size_t size)
{
    if (!toc || size < sizeof(toc->size))
        return;
    memset(toc, 0, size);
    toc->size = size;
}

/* Sessions where nothing says: data tracks after the last audio track
 * are an Enhanced CD's second session (the TOC of a disc image, or one
 * from a log or cue sheet); everything else the first. */
int32_t madrip_toc_disc_start(const madrip_toc *toc, int i)
{
    int32_t shift = 0;
    for (int k = 1; k <= i && k < toc->track_count; k++) {
        const madrip_track *prev = &toc->tracks[k - 1], *t = &toc->tracks[k];
        int32_t end = prev->start + prev->length + shift;
        if (t->session > prev->session &&
            t->start + shift < end + MADRIP_SESSION_GAP)
            shift = end + MADRIP_SESSION_GAP - t->start;
    }
    return (i < toc->track_count ? toc->tracks[i].start : toc->leadout) + shift;
}

void madrip_toc_guess_sessions(madrip_toc *toc)
{
    int last_audio = -1;
    for (int i = 0; i < toc->track_count; i++)
        if (toc->tracks[i].audio)
            last_audio = i;
    toc->session_count = 1;
    for (int i = 0; i < toc->track_count; i++) {
        madrip_track *t = &toc->tracks[i];
        t->session = last_audio >= 0 && i > last_audio && !t->audio ? 2 : 1;
        if (t->session == 2)
            toc->session_count = 2;
    }
}

/* Each track's session: the drive's, where libcdio can say where the
 * last begins (two at most, as a CD player's discs have); else guessed. */
static void set_sessions(madrip_drive *drive, madrip_toc *toc)
{
    lsn_t last = 0;
    if (cdio_get_last_session(drive->cdio, &last) != DRIVER_OP_SUCCESS ||
        last <= 0) {
        madrip_toc_guess_sessions(toc);
        return;
    }
    toc->session_count = 1;
    for (int i = 0; i < toc->track_count; i++) {
        madrip_track *t = &toc->tracks[i];
        t->session = t->start >= last ? 2 : 1;
        if (t->session == 2)
            toc->session_count = 2;
    }
}

static madrip_status read_toc_in(madrip_drive *drive, madrip_toc *toc,
                                 madrip_error *err)
{
    if (!drive || !toc)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no drive or no place for the TOC");
    size_t size = toc->size;
    if (size < TOC_FIRST)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "a TOC that madrip_toc_init() did not make "
                                "ready, or of a size madrip does not know");
    /* Every field is the first version's: what a newer caller has past
     * them is left empty. */
    memset(toc, 0, size);
    toc->size = size;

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
                                    "%s: track %d has no start", drive->device,
                                    t);
        track->number = t;
        track->start = start;
        track->audio =
            cdio_get_track_format(drive->cdio, t) == TRACK_FORMAT_AUDIO;
        track->preemphasis =
            cdio_get_track_preemphasis(drive->cdio, t) == CDIO_TRACK_FLAG_TRUE;
        track->copy_permitted =
            cdio_get_track_copy_permit(drive->cdio, t) == CDIO_TRACK_FLAG_TRUE;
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
            track->pregap =
                pregap != CDIO_INVALID_LSN && pregap <= start ? pregap : start;
        }
    }

    for (int i = 0; i < count; i++) {
        madrip_track *track = &toc->tracks[i];
        int32_t end = i + 1 < count ? toc->tracks[i + 1].start : leadout;
        /* A disc image's data track follows the audio directly: the gap
         * exists only on the disc. */
        if (!drive->is_image && track->audio && i + 1 < count &&
            !toc->tracks[i + 1].audio &&
            end - track->start > MADRIP_SESSION_GAP)
            end -= MADRIP_SESSION_GAP;
        if (end <= track->start)
            return madrip_set_error(err, MADRIP_ERR_NO_DISC,
                                    "%s: track %d ends before it starts",
                                    drive->device, track->number);
        track->length = end - track->start;
    }

    set_sessions(drive, toc);
    copy_code(drive, "MCN", 0, toc->mcn, 13, false, cdio_get_mcn(drive->cdio));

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

int32_t madrip_toc_hidden_sectors(const madrip_toc *toc)
{
    if (!toc || toc->track_count < 1 || !toc->tracks[0].audio ||
        toc->tracks[0].start <= 0)
        return 0;
    return toc->tracks[0].start;
}

const madrip_track *madrip_toc_track(const madrip_toc *toc, int number)
{
    if (!toc || number < toc->first_track ||
        number >= toc->first_track + toc->track_count)
        return NULL;
    return &toc->tracks[number - toc->first_track];
}
