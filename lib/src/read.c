/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cdio/paranoia/paranoia.h>

#include "internal.h"

#if defined(_MSC_VER)
#define MADRIP_THREAD_LOCAL __declspec(thread)
#else
#define MADRIP_THREAD_LOCAL _Thread_local
#endif

/* Sectors per read without paranoia: 26 is what most drives take in one
 * READ CD command (64 KiB). */
#define DIRECT_CHUNK 26

#define SAMPLES_PER_SECTOR (MADRIP_FRAMES_PER_SECTOR * MADRIP_CHANNELS)

void madrip_read_options_init(madrip_read_options *options)
{
    if (!options)
        return;
    memset(options, 0, sizeof(*options));
    options->paranoia = -1;
}

static bool host_is_big_endian(void)
{
    const uint16_t one = 1;
    return *(const uint8_t *)&one == 0;
}

/* CD-DA samples are little-endian. */
static void le_to_host(int16_t *samples, size_t n)
{
    if (!host_is_big_endian())
        return;
    for (size_t i = 0; i < n; i++) {
        uint16_t v = (uint16_t)samples[i];
        samples[i] = (int16_t)(uint16_t)((v >> 8) | (v << 8));
    }
}

/* Passing one sector on to the caller, which can stop the read. */
static madrip_status deliver(const madrip_read_options *o, const int16_t *s,
                             int32_t done, int32_t total, madrip_error *err)
{
    if (o->sink(o->sink_opaque, s, MADRIP_FRAMES_PER_SECTOR) != 0)
        return madrip_set_error(err, MADRIP_ERR_SINK,
                                "the output failed after %d sectors", done);
    if (o->stats)
        o->stats->sectors++;
    if (o->progress && !o->progress(o->progress_opaque, done + 1, total))
        return madrip_set_error(err, MADRIP_ERR_CANCELLED, "cancelled");
    return MADRIP_OK;
}

static madrip_status read_direct(madrip_drive *drive, int32_t start,
                                 int32_t length, const madrip_read_options *o,
                                 madrip_error *err)
{
    int16_t *buf = malloc((size_t)DIRECT_CHUNK * MADRIP_SECTOR_BYTES);
    if (!buf)
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");

    madrip_status st = MADRIP_OK;
    for (int32_t done = 0; done < length && st == MADRIP_OK;) {
        int32_t n = length - done < DIRECT_CHUNK ? length - done
                                                  : DIRECT_CHUNK;
        if (cdio_read_audio_sectors(drive->cdio, buf, start + done,
                                    (uint32_t)n) != DRIVER_OP_SUCCESS) {
            if (o->stats)
                o->stats->read_errors++;
            st = madrip_set_error(err, MADRIP_ERR_READ,
                                  "%s: reading sectors %d to %d failed",
                                  drive->device, start + done,
                                  start + done + n - 1);
            break;
        }
        le_to_host(buf, (size_t)n * SAMPLES_PER_SECTOR);
        for (int32_t i = 0; i < n && st == MADRIP_OK; i++, done++)
            st = deliver(o, buf + (size_t)i * SAMPLES_PER_SECTOR, done,
                         length, err);
    }

    free(buf);
    return st;
}

/* Paranoia's callback takes no user pointer, so it finds the read's
 * statistics through a thread-local: reads on other threads have their
 * own. */
static MADRIP_THREAD_LOCAL madrip_read_stats *current_stats;

static void paranoia_callback(long position, paranoia_cb_mode_t mode)
{
    (void)position;
    madrip_read_stats *s = current_stats;
    if (!s)
        return;
    switch (mode) {
    case PARANOIA_CB_READERR:
        s->read_errors++;
        break;
    case PARANOIA_CB_SKIP:
        s->skips++;
        break;
    case PARANOIA_CB_DRIFT:
        s->drift++;
        break;
    case PARANOIA_CB_FIXUP_EDGE:
    case PARANOIA_CB_FIXUP_ATOM:
    case PARANOIA_CB_FIXUP_DROPPED:
    case PARANOIA_CB_FIXUP_DUPED:
        s->fixups++;
        break;
    default:
        break;
    }
}

static madrip_status open_cdda(madrip_drive *drive, madrip_error *err)
{
    if (drive->cdda)
        return MADRIP_OK;

    char *msg = NULL;
    cdrom_drive_t *cdda = cdio_cddap_identify_cdio(drive->cdio,
                                                   CDDA_MESSAGE_LOGIT, &msg);
    if (!cdda) {
        madrip_status st = madrip_set_error(
            err, MADRIP_ERR_OPEN, "%s: cannot read audio%s%s", drive->device,
            msg ? ": " : "", msg ? msg : "");
        cdio_cddap_free_messages(msg);
        return st;
    }
    if (msg)
        madrip_log(MADRIP_LOG_DEBUG, "cdda: %s", msg);
    cdio_cddap_free_messages(msg);
    cdio_cddap_verbose_set(cdda, CDDA_MESSAGE_FORGETIT, CDDA_MESSAGE_FORGETIT);

    /* Take the samples as little-endian, as MMC delivers them, instead of
     * letting paranoia guess from the audio: on noise or near-silence its
     * guess can be wrong, and it would then swap correct data. */
    cdda->bigendianp = 0;

    if (cdio_cddap_open(cdda) != 0) {
        cdio_cddap_close_no_free_cdio(cdda);
        return madrip_set_error(err, MADRIP_ERR_OPEN,
                                "%s: cannot open for audio reads",
                                drive->device);
    }
    drive->cdda = cdda;
    return MADRIP_OK;
}

static madrip_status read_paranoia(madrip_drive *drive, int32_t start,
                                   int32_t length, int mode, int retries,
                                   const madrip_read_options *o,
                                   madrip_error *err)
{
    madrip_status st = open_cdda(drive, err);
    if (st != MADRIP_OK)
        return st;

    cdrom_paranoia_t *p = cdio_paranoia_init(drive->cdda);
    if (!p)
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY,
                                "cannot set up paranoia");
    cdio_paranoia_modeset(p, mode);
    cdio_paranoia_seek(p, start, SEEK_SET);

    madrip_read_stats *saved = current_stats;
    current_stats = o->stats;

    for (int32_t done = 0; done < length && st == MADRIP_OK; done++) {
        int16_t *buf = cdio_paranoia_read_limited(p, paranoia_callback,
                                                  retries);
        char *msg = cdio_cddap_errors(drive->cdda);
        if (msg)
            madrip_log(MADRIP_LOG_WARNING, "%s: sector %d: %s", drive->device,
                       start + done, msg);
        if (!buf) {
            st = madrip_set_error(err, MADRIP_ERR_READ,
                                  "%s: reading sector %d failed%s%s",
                                  drive->device, start + done,
                                  msg ? ": " : "", msg ? msg : "");
        }
        cdio_cddap_free_messages(msg);
        if (buf)
            st = deliver(o, buf, done, length, err);
    }

    current_stats = saved;
    cdio_paranoia_free(p);
    return st;
}

madrip_status madrip_read_audio(madrip_drive *drive, int32_t start,
                                int32_t length,
                                const madrip_read_options *options,
                                madrip_error *err)
{
    if (!drive || !options || !options->sink)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no drive, options or sink");
    if (options->stats)
        memset(options->stats, 0, sizeof(*options->stats));

    lsn_t leadout = cdio_get_track_lsn(drive->cdio, CDIO_CDROM_LEADOUT_TRACK);
    if (leadout == CDIO_INVALID_LSN)
        return madrip_set_error(err, MADRIP_ERR_NO_DISC, "%s: no disc",
                                drive->device);
    if (start < 0 || length <= 0 || start > leadout ||
        length > leadout - start)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "sectors %d to %d are outside the disc, "
                                "which ends at %d",
                                start, start + length - 1, leadout - 1);

    int level = options->paranoia;
    if (level < 0)
        level = drive->is_image ? MADRIP_PARANOIA_OFF : MADRIP_PARANOIA_FULL;
    int retries = options->max_retries > 0 ? options->max_retries : 20;

    madrip_status st;
    switch (level) {
    case MADRIP_PARANOIA_OFF:
        st = read_direct(drive, start, length, options, err);
        break;
    case MADRIP_PARANOIA_OVERLAP:
        st = read_paranoia(drive, start, length, PARANOIA_MODE_OVERLAP,
                           retries, options, err);
        break;
    case MADRIP_PARANOIA_FULL:
        st = read_paranoia(drive, start, length,
                           PARANOIA_MODE_FULL ^ PARANOIA_MODE_NEVERSKIP,
                           retries, options, err);
        break;
    default:
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "unknown paranoia level %d", level);
    }

    if (st == MADRIP_OK)
        madrip_clear_error(err);
    return st;
}

madrip_status madrip_read_track(madrip_drive *drive, const madrip_toc *toc,
                                int number,
                                const madrip_read_options *options,
                                madrip_error *err)
{
    const madrip_track *track = madrip_toc_track(toc, number);
    if (!track)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "there is no track %d", number);
    if (!track->audio)
        return madrip_set_error(err, MADRIP_ERR_NOT_AUDIO,
                                "track %d holds data, not audio", number);
    return madrip_read_audio(drive, track->start, track->length, options,
                             err);
}
