/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cdio/paranoia/paranoia.h>

#include "internal.h"

#include <cdio/mmc_ll_cmds.h>
#include <madrip/core.h>

/* Sectors per read without paranoia: 26 is what most drives take in one
 * READ CD command (64 KiB); a drive's own most can be less. */
#define DIRECT_CHUNK MADRIP_DEFAULT_READ_SECTORS

#define SAMPLES_PER_SECTOR (MADRIP_FRAMES_PER_SECTOR * MADRIP_CHANNELS)

void madrip_read_options_init_sized(madrip_read_options *options, size_t size)
{
    if (!options || size < sizeof(options->size))
        return;
    memset(options, 0, size);
    options->size = size;
    MADRIP_SET_DEFAULT(options, paranoia, MADRIP_PARANOIA_AUTO);
}

void madrip_read_stats_init(madrip_read_stats *stats)
{
    memset(stats, 0, sizeof(*stats));
    stats->size = sizeof(*stats);
}

/* The first version's fields: all of them. */
#define READ_OPTIONS_FIRST MADRIP_FIELD_END(madrip_read_options, cancel_data)

bool madrip_read_options_in(const madrip_read_options *options,
                            madrip_read_options *out)
{
    madrip_read_options_init(out);
    return madrip_sized_in(out, sizeof(*out), options, READ_OPTIONS_FIRST);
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

/* The read offset: the sectors are read as they come, and the shaper
 * passes the sink the audio @offset frames later (earlier if negative),
 * which is where a drive with that offset put it.  Sectors outside what
 * the drive can read (before the disc, past the audio session) are
 * silence, as EAC and the AccurateRip database have them. */
typedef struct shaper {
    const madrip_read_options *o;
    madrip_read_stats *stats; /* NULL: not counted */
    madrip_error *err;
    int32_t total; /* sectors to pass on */
    int32_t done;
    size_t shift;  /* frames into the first sector read */
    bool have_prev;
    int16_t prev[SAMPLES_PER_SECTOR];
    int16_t out[SAMPLES_PER_SECTOR];
} shaper;

static const int16_t silence[SAMPLES_PER_SECTOR] = {0};

/* Passing one sector on to the caller, which can stop the read. */
static madrip_status deliver(shaper *sh, const int16_t *s)
{
    const madrip_read_options *o = sh->o;
    if (sh->done >= sh->total)
        return MADRIP_OK;
    madrip_status st = madrip_pcm_feed(o->sink, o->sink_data, s,
                                       MADRIP_FRAMES_PER_SECTOR, sh->err);
    if (st != MADRIP_OK)
        return st;
    sh->done++;
    if (sh->stats)
        sh->stats->sectors++;
    if (o->progress)
        o->progress(o->progress_data, sh->done, sh->total);
    if (o->cancel && o->cancel(o->cancel_data))
        return madrip_set_error(sh->err, MADRIP_ERR_CANCELLED, "cancelled");
    return MADRIP_OK;
}

/* The next sector read, or NULL for silence. */
static madrip_status feed(shaper *sh, const int16_t *sector)
{
    if (!sector)
        sector = silence;
    if (sh->shift == 0)
        return deliver(sh, sector);
    size_t tail = sh->shift * MADRIP_CHANNELS;
    if (sh->have_prev) {
        memcpy(sh->out, sh->prev + tail,
               (SAMPLES_PER_SECTOR - tail) * sizeof(int16_t));
        memcpy(sh->out + SAMPLES_PER_SECTOR - tail, sector,
               tail * sizeof(int16_t));
    }
    memcpy(sh->prev, sector, sizeof(sh->prev));
    bool first = !sh->have_prev;
    sh->have_prev = true;
    return first ? MADRIP_OK : deliver(sh, sh->out);
}

/* Sectors per READ CD with C2 pointers: 2646 bytes each, within the
 * 64 KiB a command takes on every drive. */
#define C2_CHUNK 24
#define C2_SECTOR (MADRIP_SECTOR_BYTES + 294)

bool madrip_drive_has_c2(const madrip_drive *drive)
{
    return drive && !drive->is_image && drive->c2 > 0;
}

/* @n sectors from @lsn with their C2 pointers, the audio to @samples (as
 * read, little-endian) and the sectors flagged counted; false if the
 * drive would not. */
static bool read_c2(madrip_drive *drive, unsigned char *raw, int16_t *samples,
                    int32_t lsn, int32_t n, int32_t *flagged)
{
    if (mmc_read_cd(drive->cdio, raw, lsn, 0 /* any type */, false, false, 0,
                    true /* user data */, false, 1 /* C2 pointers */, 0,
                    C2_SECTOR, (uint32_t)n) != DRIVER_OP_SUCCESS)
        return false;
    for (int32_t i = 0; i < n; i++) {
        const unsigned char *s = raw + (size_t)i * C2_SECTOR;
        memcpy(samples + (size_t)i * SAMPLES_PER_SECTOR, s,
               MADRIP_SECTOR_BYTES);
        bool any = false;
        for (size_t k = MADRIP_SECTOR_BYTES; k < C2_SECTOR && !any; k++)
            any = s[k] != 0;
        *flagged += any;
        int64_t at = (int64_t)lsn + i - drive->c2_map_first;
        if (any && drive->c2_map && at >= 0 && at < drive->c2_map_count)
            drive->c2_map[at] = 1;
    }
    return true;
}

void madrip_drive_c2_map(madrip_drive *drive, unsigned char *map, int64_t first,
                         int32_t count)
{
    drive->c2_map = map;
    drive->c2_map_first = first;
    drive->c2_map_count = map ? count : 0;
}

static bool drive_timed_read_in(madrip_drive *drive, int32_t lsn, int *ms)
{
    int16_t buf[SAMPLES_PER_SECTOR];
    int64_t began = madrip_monotonic_ms();
    bool ok =
        cdio_read_audio_sectors(drive->cdio, buf, lsn, 1) == DRIVER_OP_SUCCESS;
    *ms = (int)(madrip_monotonic_ms() - began);
    return ok;
}

bool madrip_drive_timed_read(madrip_drive *drive, int32_t lsn, int *ms)
{
    madrip_ctx *saved = madrip_use_ctx(drive ? drive->ctx : NULL);
    bool ret = drive_timed_read_in(drive, lsn, ms);
    madrip_restore_ctx(saved);
    return ret;
}

/* One command's read of @n sectors from @lsn: their audio to @samples
 * (as read, little-endian), the sectors flagged by C2 pointers added to
 * *@flagged; false if the drive would not. */
typedef bool (*sector_reader)(madrip_drive *drive, void *opaque,
                              int16_t *samples, int32_t lsn, int32_t n,
                              int32_t *flagged);

static bool plain_reader(madrip_drive *drive, void *opaque, int16_t *samples,
                         int32_t lsn, int32_t n, int32_t *flagged)
{
    (void)opaque;
    (void)flagged;
    return cdio_read_audio_sectors(drive->cdio, samples, lsn, (uint32_t)n) ==
           DRIVER_OP_SUCCESS;
}

static bool c2_reader(madrip_drive *drive, void *opaque, int16_t *samples,
                      int32_t lsn, int32_t n, int32_t *flagged)
{
    return read_c2(drive, opaque, samples, lsn, n, flagged);
}

/* @n sectors of @sector_bytes each from @lsn, which one read of them all
 * did not get: read again, and if that fails too, in smaller reads, down
 * to MADRIP_MIN_READ_SECTORS.  If smaller reads get them all, the drive
 * takes no reads of @n: its reads are no larger than those from now on,
 * as it says (once).  False, nothing changed, if they cannot be read:
 * a read error, not the size. */
static bool read_again(madrip_drive *drive, sector_reader rd, void *opaque,
                       int sector_bytes, int16_t *samples, int32_t lsn,
                       int32_t n, int32_t *flagged)
{
    int32_t got = 0;
    if (rd(drive, opaque, samples, lsn, n, &got)) {
        *flagged += got;
        return true;
    }
    int32_t sizes[8];
    int count = 0;
    for (int32_t size = n / 2; size >= MADRIP_MIN_READ_SECTORS && count < 7;
         size /= 2)
        sizes[count++] = size;
    if (n > MADRIP_MIN_READ_SECTORS &&
        (!count || sizes[count - 1] > MADRIP_MIN_READ_SECTORS))
        sizes[count++] = MADRIP_MIN_READ_SECTORS;
    for (int i = 0; i < count; i++) {
        bool ok = true;
        got = 0;
        for (int32_t d = 0; d < n && ok; d += sizes[i]) {
            int32_t k = n - d < sizes[i] ? n - d : sizes[i];
            ok = rd(drive, opaque, samples + (size_t)d * SAMPLES_PER_SECTOR,
                    lsn + d, k, &got);
        }
        if (!ok)
            continue;
        *flagged += got;
        int audio = (int)((long)sizes[i] * sector_bytes / MADRIP_SECTOR_BYTES);
        if (!drive->fallback || audio < drive->fallback) {
            drive->fallback = audio > 0 ? audio : 1;
            drive->fallback_from =
                (int)((long)n * sector_bytes / MADRIP_SECTOR_BYTES);
            madrip_log(drive->ctx, MADRIP_LOG_WARNING,
                       "%s: reads of %d sectors (%ld bytes) failed, of %d "
                       "did not: reading at most %d sectors at a time from "
                       "now on",
                       drive->device, n, (long)n * sector_bytes, sizes[i],
                       drive->fallback);
        }
        return true;
    }
    return false;
}

/* For the tests alone (built with -Dtest-hooks=true), and disc images
 * alone, which read alike each time:
 * MADRIP_TEST_FLAKY=LSN:COUNT:READS[:c2] makes plain reads of
 * sectors [LSN, LSN + COUNT) come back wrong, otherwise each time, their
 * first READS times (and flagged by C2, with :c2), as a worn disc's
 * might.  Each drive opened counts its own reads: a drive is used from
 * one thread at a time, so they need no lock. */
void madrip_drive_flaky_init(madrip_drive *drive)
{
#ifndef MADRIP_TEST_HOOKS
    (void)drive;
#else
    const char *v = drive->is_image ? getenv("MADRIP_TEST_FLAKY") : NULL;
    long a, b, c;
    char flag[4] = "";
    if (!v || sscanf(v, "%ld:%ld:%ld:%3s", &a, &b, &c, flag) < 3 || a < 0 ||
        a > INT32_MAX || b <= 0 || b >= 100000 || c < 0 || c > INT32_MAX)
        return;
    struct madrip_flaky *f = calloc(1, sizeof(*f));
    if (!f || !(f->done = calloc((size_t)b, sizeof(*f->done)))) {
        free(f);
        return;
    }
    f->first = (int32_t)a;
    f->count = (int32_t)b;
    f->reads = (int32_t)c;
    f->c2 = strcmp(flag, "c2") == 0;
    drive->flaky = f;
#endif
}

static void test_flaky(madrip_drive *drive, int16_t *samples, int32_t lsn,
                       int32_t n, madrip_read_stats *stats)
{
    struct madrip_flaky *f = drive->flaky;
    if (!f)
        return;
    for (int32_t i = 0; i < n; i++) {
        int32_t k = lsn + i - f->first;
        if (k < 0 || k >= f->count || f->done[k] >= f->reads)
            continue;
        f->done[k]++;
        int16_t *s = samples + (size_t)i * SAMPLES_PER_SECTOR;
        for (int j = 0; j < SAMPLES_PER_SECTOR; j++)
            s[j] = (int16_t)(s[j] ^ (7 * f->done[k] + j % 5 + 1));
        if (f->c2) {
            int64_t at = (int64_t)lsn + i - drive->c2_map_first;
            if (drive->c2_map && at >= 0 && at < drive->c2_map_count)
                drive->c2_map[at] = 1;
            if (stats) {
                stats->c2 = true;
                stats->c2_sectors++;
            }
        }
    }
}

static madrip_status read_direct(madrip_drive *drive, int32_t start,
                                 int32_t length, shaper *sh, madrip_error *err)
{
    bool c2 = sh->o->c2 && madrip_drive_has_c2(drive);
    if (c2) {
        const int32_t chunk = madrip_drive_chunk(drive, C2_CHUNK, C2_SECTOR);
        unsigned char *raw = malloc((size_t)chunk * C2_SECTOR);
        int16_t *samples = malloc((size_t)chunk * MADRIP_SECTOR_BYTES);
        madrip_status st =
            raw && samples
                ? MADRIP_OK
                : madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
        int32_t flagged = 0;
        int32_t done = 0;
        int32_t size = chunk;
        while (st == MADRIP_OK && done < length) {
            int32_t n = length - done < size ? length - done : size;
            if (!read_c2(drive, raw, samples, start + done, n, &flagged) &&
                !read_again(drive, c2_reader, raw, C2_SECTOR, samples,
                            start + done, n, &flagged)) {
                if (done == 0) {
                    /* The drive says it gives them, but will not: plain
                     * reads, from now on. */
                    drive->c2 = -1;
                    break;
                }
                if (sh->stats)
                    sh->stats->read_errors++;
                st = madrip_set_error(
                    err, MADRIP_ERR_READ, "%s: reading sectors %d to %d failed",
                    drive->device, start + done, start + done + n - 1);
                break;
            }
            le_to_host(samples, (size_t)n * SAMPLES_PER_SECTOR);
            for (int32_t i = 0; i < n && st == MADRIP_OK; i++, done++)
                st = feed(sh, samples + (size_t)i * SAMPLES_PER_SECTOR);
            size = madrip_drive_chunk(drive, C2_CHUNK, C2_SECTOR);
        }
        free(raw);
        free(samples);
        if (st != MADRIP_OK || done == length) {
            if (sh->stats) {
                sh->stats->c2 = true;
                sh->stats->c2_sectors += flagged;
            }
            return st;
        }
    }

    const int32_t chunk =
        madrip_drive_chunk(drive, DIRECT_CHUNK, MADRIP_SECTOR_BYTES);
    int16_t *buf = malloc((size_t)chunk * MADRIP_SECTOR_BYTES);
    if (!buf)
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");

    madrip_status st = MADRIP_OK;
    int32_t size = chunk;
    int32_t none = 0;
    for (int32_t done = 0; done < length && st == MADRIP_OK;) {
        int32_t n = length - done < size ? length - done : size;
        if (cdio_read_audio_sectors(drive->cdio, buf, start + done,
                                    (uint32_t)n) != DRIVER_OP_SUCCESS &&
            !read_again(drive, plain_reader, NULL, MADRIP_SECTOR_BYTES, buf,
                        start + done, n, &none)) {
            if (sh->stats)
                sh->stats->read_errors++;
            st = madrip_set_error(
                err, MADRIP_ERR_READ, "%s: reading sectors %d to %d failed",
                drive->device, start + done, start + done + n - 1);
            break;
        }
        le_to_host(buf, (size_t)n * SAMPLES_PER_SECTOR);
        test_flaky(drive, buf, start + done, n, sh->stats);
        for (int32_t i = 0; i < n && st == MADRIP_OK; i++, done++)
            st = feed(sh, buf + (size_t)i * SAMPLES_PER_SECTOR);
        size = madrip_drive_chunk(drive, DIRECT_CHUNK, MADRIP_SECTOR_BYTES);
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
    case PARANOIA_CB_CACHEERR:
        s->cache_errors++;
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
    cdrom_drive_t *cdda =
        cdio_cddap_identify_cdio(drive->cdio, CDDA_MESSAGE_LOGIT, &msg);
    if (!cdda) {
        madrip_status st =
            madrip_set_error(err, MADRIP_ERR_OPEN, "%s: cannot read audio%s%s",
                             drive->device, msg ? ": " : "", msg ? msg : "");
        cdio_cddap_free_messages(msg);
        return st;
    }
    if (msg)
        madrip_log(drive->ctx, MADRIP_LOG_DEBUG, "cdda: %s", msg);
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
    drive->cdda_nsectors = cdda->nsectors;
    return MADRIP_OK;
}

static madrip_status read_paranoia(madrip_drive *drive, int32_t start,
                                   int32_t length, int mode, int retries,
                                   shaper *sh, madrip_error *err)
{
    madrip_status st = open_cdda(drive, err);
    if (st != MADRIP_OK)
        return st;

    /* Paranoia reads as many sectors at a time as it took the drive to
     * take, unless the drive's own setting says otherwise. */
    int own = drive->cdda_nsectors > 0 ? drive->cdda_nsectors
                                       : MADRIP_DEFAULT_READ_SECTORS;
    drive->cdda->nsectors = madrip_drive_chunk(drive, own, MADRIP_SECTOR_BYTES);
    cdrom_paranoia_t *p = cdio_paranoia_init(drive->cdda);
    if (!p)
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY,
                                "cannot set up paranoia");
    cdio_paranoia_modeset(p, mode);
    cdio_paranoia_seek(p, start, SEEK_SET);

    madrip_read_stats *saved = current_stats;
    current_stats = sh->stats;

    for (int32_t done = 0; done < length && st == MADRIP_OK; done++) {
        int16_t *buf =
            cdio_paranoia_read_limited(p, paranoia_callback, retries);
        char *msg = cdio_cddap_errors(drive->cdda);
        if (msg)
            madrip_log(drive->ctx, MADRIP_LOG_WARNING, "%s: sector %d: %s",
                       drive->device, start + done, msg);
        if (!buf) {
            st = madrip_set_error(
                err, MADRIP_ERR_READ, "%s: reading sector %d failed%s%s",
                drive->device, start + done, msg ? ": " : "", msg ? msg : "");
        }
        cdio_cddap_free_messages(msg);
        if (buf)
            st = feed(sh, buf);
    }

    current_stats = saved;
    cdio_paranoia_free(p);
    return st;
}

/* Read [@start, @start + @length) shifted by the read offset, the drive
 * reading at most up to @readable_end. */
static madrip_status read_range_in(madrip_drive *drive, int32_t start,
                                   int32_t length, int32_t readable_end,
                                   const madrip_read_options *caller,
                                   madrip_read_stats *stats, madrip_error *err)
{
    madrip_read_options own;
    const madrip_read_options *options =
        madrip_read_options_in(caller, &own) ? &own : NULL;
    if (!drive || !options || !options->sink)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no drive, options (of a size madrip "
                                "knows) or sink");
    if (options->offset < -MADRIP_MAX_OFFSET ||
        options->offset > MADRIP_MAX_OFFSET)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "a read offset of %d samples is more than "
                                "%d",
                                options->offset, MADRIP_MAX_OFFSET);

    madrip_paranoia level = options->paranoia;
    if (level == MADRIP_PARANOIA_AUTO)
        level = drive->is_image ? MADRIP_PARANOIA_OFF : MADRIP_PARANOIA_FULL;
    int retries = options->max_retries > 0 ? options->max_retries : 20;
    int mode;
    switch (level) {
    case MADRIP_PARANOIA_OFF:
        mode = -1;
        break;
    case MADRIP_PARANOIA_OVERLAP:
        mode = PARANOIA_MODE_OVERLAP;
        break;
    case MADRIP_PARANOIA_FULL:
        mode = PARANOIA_MODE_FULL ^ PARANOIA_MODE_NEVERSKIP;
        break;
    default:
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "unknown paranoia level %d", (int)level);
    }

    /* The frames wanted, and the sectors holding them: one more when they
     * do not start on a sector boundary. */
    int64_t first_frame =
        (int64_t)start * MADRIP_FRAMES_PER_SECTOR + options->offset;
    int64_t first_sector =
        first_frame >= 0 ? first_frame / MADRIP_FRAMES_PER_SECTOR
                         : -((-first_frame + MADRIP_FRAMES_PER_SECTOR - 1) /
                             MADRIP_FRAMES_PER_SECTOR);
    shaper *sh = calloc(1, sizeof(*sh));
    if (!sh)
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    sh->o = options;
    sh->stats = stats;
    sh->err = err;
    sh->total = length;
    sh->shift = (size_t)(first_frame - first_sector * MADRIP_FRAMES_PER_SECTOR);
    int64_t count = length + (sh->shift ? 1 : 0);

    /* What of that the drive can read; silence around it. */
    int64_t lo = first_sector < 0 ? 0 : first_sector;
    int64_t hi = first_sector + count;
    if (hi > readable_end)
        hi = readable_end;
    madrip_status st = MADRIP_OK;
    for (int64_t s = first_sector; s < lo && st == MADRIP_OK; s++)
        st = feed(sh, NULL);
    if (st == MADRIP_OK && hi > lo) {
        if (mode < 0)
            st = read_direct(drive, (int32_t)lo, (int32_t)(hi - lo), sh, err);
        else
            st = read_paranoia(drive, (int32_t)lo, (int32_t)(hi - lo), mode,
                               retries, sh, err);
    }
    for (int64_t s = hi > lo ? hi : lo;
         s < first_sector + count && st == MADRIP_OK; s++)
        st = feed(sh, NULL);
    free(sh);

    if (st == MADRIP_OK)
        madrip_clear_error(err);
    return st;
}

static madrip_status read_range(madrip_drive *drive, int32_t start,
                                int32_t length, int32_t readable_end,
                                const madrip_read_options *caller,
                                madrip_read_stats *stats, madrip_error *err)
{
    madrip_ctx *saved = madrip_use_ctx(drive ? drive->ctx : NULL);
    madrip_status ret =
        read_range_in(drive, start, length, readable_end, caller, stats, err);
    madrip_restore_ctx(saved);
    return ret;
}

/* The gap before an Enhanced CD's data session, as toc.c has it. */
#define CD_EXTRA_GAP 11400

/* Whether the sectors [@start, @start + @length) are all audio, of one run
 * of audio tracks (with what is before track 1, if it is audio): not a
 * data track's, nor the gap before a data session, which a drive has no
 * audio for.  *@run_end: where the run ends, which reading with an offset
 * does not go past. */
static madrip_status audio_run(madrip_drive *drive, int32_t start,
                               int32_t length, int32_t leadout,
                               int32_t *run_end, madrip_error *err)
{
    track_t first = cdio_get_first_track_num(drive->cdio);
    track_t count = cdio_get_num_tracks(drive->cdio);
    if (first == CDIO_INVALID_TRACK || count == CDIO_INVALID_TRACK ||
        count == 0)
        return madrip_set_error(err, MADRIP_ERR_NO_DISC,
                                "%s: no table of contents", drive->device);
    int32_t end = start + length, lo = 0, audio_from = -1;
    for (int i = 0; i < count; i++) {
        track_t t = (track_t)(first + i);
        bool audio =
            cdio_get_track_format(drive->cdio, t) == TRACK_FORMAT_AUDIO;
        bool next_data = i + 1 < count &&
                         cdio_get_track_format(drive->cdio, (track_t)(t + 1)) !=
                             TRACK_FORMAT_AUDIO;
        lsn_t next = i + 1 < count
                         ? cdio_get_track_lsn(drive->cdio, (track_t)(t + 1))
                         : leadout;
        lsn_t at = cdio_get_track_lsn(drive->cdio, t);
        if (at == CDIO_INVALID_LSN || next == CDIO_INVALID_LSN)
            return madrip_set_error(err, MADRIP_ERR_NO_DISC,
                                    "%s: track %d has no start", drive->device,
                                    next == CDIO_INVALID_LSN ? t + 1 : t);
        int32_t hi = next, gap = 0;
        if (!drive->is_image && audio && next_data && hi - at > CD_EXTRA_GAP)
            gap = CD_EXTRA_GAP;
        hi -= gap;
        /* [lo, hi) is the track's, with what is before track 1; [hi, next)
         * the gap after it. */
        if (!audio) {
            audio_from = -1;
            if (start < next && end > lo)
                return madrip_set_error(err, MADRIP_ERR_NOT_AUDIO,
                                        "sector %d is track %d's, which "
                                        "holds data, not audio",
                                        start > lo ? start : lo, t);
        } else {
            if (audio_from < 0)
                audio_from = lo;
            if (start >= hi && start < next)
                return madrip_set_error(err, MADRIP_ERR_NOT_AUDIO,
                                        "sector %d is in the gap before the "
                                        "data session, not audio",
                                        start);
            /* The run's last track: what is asked for ends in it. */
            if ((i + 1 == count || next_data) && start >= audio_from &&
                start < hi) {
                if (end > hi && gap)
                    return madrip_set_error(err, MADRIP_ERR_NOT_AUDIO,
                                            "sector %d is in the gap before "
                                            "the data session, not audio",
                                            hi);
                if (end > hi)
                    return madrip_set_error(err, MADRIP_ERR_NOT_AUDIO,
                                            "sector %d is track %d's, which "
                                            "holds data, not audio",
                                            hi, t + 1);
                *run_end = hi;
                return MADRIP_OK;
            }
        }
        lo = next;
    }
    *run_end = leadout;
    return MADRIP_OK;
}

madrip_status madrip_read_audio_into(madrip_drive *drive, int32_t start,
                                     int32_t length,
                                     const madrip_read_options *options,
                                     madrip_read_stats *stats,
                                     madrip_error *err)
{
    if (!drive)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT, "no drive");
    lsn_t leadout = cdio_get_track_lsn(drive->cdio, CDIO_CDROM_LEADOUT_TRACK);
    if (leadout == CDIO_INVALID_LSN)
        return madrip_set_error(err, MADRIP_ERR_NO_DISC, "%s: no disc",
                                drive->device);
    if (start < 0 || length <= 0 || start > leadout || length > leadout - start)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "sectors %d to %d are outside the disc, "
                                "which ends at %d",
                                start, start + length - 1, leadout - 1);
    int32_t run_end = leadout;
    madrip_status st = audio_run(drive, start, length, leadout, &run_end, err);
    if (st != MADRIP_OK)
        return st;
    return read_range(drive, start, length, run_end, options, stats, err);
}

/* The end of the run of audio tracks track @number is in: a positive
 * offset reads past the track up to it, before an Enhanced CD's gap and
 * data session. */
static int32_t audio_run_end(const madrip_toc *toc, int number)
{
    int i = number - toc->first_track;
    while (i + 1 < toc->track_count && toc->tracks[i + 1].audio)
        i++;
    return toc->tracks[i].start + toc->tracks[i].length;
}

madrip_status madrip_read_track_into(madrip_drive *drive, const madrip_toc *toc,
                                     int number,
                                     const madrip_read_options *options,
                                     madrip_read_stats *stats,
                                     madrip_error *err)
{
    const madrip_track *track = madrip_toc_track(toc, number);
    if (!track)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "there is no track %d", number);
    if (!track->audio)
        return madrip_set_error(err, MADRIP_ERR_NOT_AUDIO,
                                "track %d holds data, not audio", number);
    return read_range(drive, track->start, track->length,
                      audio_run_end(toc, number), options, stats, err);
}

madrip_status madrip_read_track_part(madrip_drive *drive, const madrip_toc *toc,
                                     int number, int32_t first, int32_t length,
                                     const madrip_read_options *options,
                                     madrip_read_stats *stats,
                                     madrip_error *err)
{
    const madrip_track *track = madrip_toc_track(toc, number);
    if (!track || !track->audio || first < 0 || length <= 0 ||
        first > track->length - length)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no sectors %d to %d of track %d", first,
                                first + length - 1, number);
    return read_range(drive, track->start + first, length,
                      audio_run_end(toc, number), options, stats, err);
}

/* The statistics a public read hands out, if wanted: NULL @out, none;
 * else the library's, in *@out whatever the read comes to. */
static madrip_status new_stats(madrip_read_stats **out,
                               madrip_read_stats **stats, madrip_error *err)
{
    *stats = NULL;
    if (!out)
        return MADRIP_OK;
    *out = NULL;
    if (!(*stats = malloc(sizeof(**stats))))
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    madrip_read_stats_init(*stats);
    *out = *stats;
    return MADRIP_OK;
}

madrip_status madrip_read_audio(madrip_drive *drive, int32_t start,
                                int32_t length,
                                const madrip_read_options *options,
                                madrip_read_stats **stats, madrip_error *err)
{
    madrip_read_stats *s;
    madrip_status st = new_stats(stats, &s, err);
    return st != MADRIP_OK
               ? st
               : madrip_read_audio_into(drive, start, length, options, s, err);
}

madrip_status madrip_read_track(madrip_drive *drive, const madrip_toc *toc,
                                int number, const madrip_read_options *options,
                                madrip_read_stats **stats, madrip_error *err)
{
    madrip_read_stats *s;
    madrip_status st = new_stats(stats, &s, err);
    return st != MADRIP_OK
               ? st
               : madrip_read_track_into(drive, toc, number, options, s, err);
}
