/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifdef __linux__
#define _XOPEN_SOURCE 700 /* realpath() */
#include <limits.h>
#endif

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cdio/memory.h>

#include "internal.h"
#include <madrip/core.h>

static char **drive_list_in(madrip_ctx *ctx, madrip_error *err)
{
    if (!ctx) {
        madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT, "no context");
        return NULL;
    }

    char **found = cdio_get_devices(DRIVER_DEVICE);
    size_t n = 0;
    while (found && found[n])
        n++;

    char **list = calloc(n + 1, sizeof(*list));
    if (!list) {
        cdio_free_device_list(found);
        madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
        return NULL;
    }
    for (size_t i = 0; i < n; i++) {
        if (!(list[i] = madrip_strdup(found[i]))) {
            madrip_drive_list_free(list);
            cdio_free_device_list(found);
            madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
            return NULL;
        }
    }
    cdio_free_device_list(found);
    madrip_clear_error(err);
    return list;
}

char **madrip_drive_list(madrip_ctx *ctx, madrip_error *err)
{
    madrip_ctx *saved = madrip_use_ctx(ctx);
    char **result = drive_list_in(ctx, err);
    madrip_restore_ctx(saved);
    return result;
}

void madrip_drive_list_free(char **devices)
{
    if (!devices)
        return;
    for (char **d = devices; *d; d++)
        free(*d);
    free(devices);
}

static bool ends_with(const char *s, const char *suffix)
{
    size_t n = strlen(s), m = strlen(suffix);
    if (n < m)
        return false;
    for (size_t i = 0; i < m; i++)
        if (tolower((unsigned char)s[n - m + i]) != suffix[i])
            return false;
    return true;
}

/* Images are opened by their extension: cdio_open() with DRIVER_UNKNOWN
 * tries the drive drivers first, and would treat a .bin as a device. */
static CdIo_t *open_cdio(const char *device)
{
    if (!device)
        return cdio_open(NULL, DRIVER_DEVICE);
    if (ends_with(device, ".cue"))
        return cdio_open_cue(device);
    if (ends_with(device, ".bin"))
        return cdio_open_bincue(device);
    if (ends_with(device, ".toc"))
        return cdio_open_cdrdao(device);
    if (ends_with(device, ".nrg"))
        return cdio_open_nrg(device);
    return cdio_open(device, DRIVER_UNKNOWN);
}

/* The most bytes the system passes @device's drive in one command, 0 if
 * it does not say: on Linux, its block queue's max_hw_sectors_kb (120
 * KiB for a drive on USB). */
static long system_max_bytes(const char *device)
{
#ifdef __linux__
    char real[PATH_MAX];
    if (!device || !realpath(device, real) || strncmp(real, "/dev/", 5) != 0)
        return 0;
    char path[PATH_MAX + 64];
    snprintf(path, sizeof(path), "/sys/block/%s/queue/max_hw_sectors_kb",
             strrchr(real, '/') + 1);
    FILE *f = fopen(path, "r");
    long kb = 0;
    if (f) {
        if (fscanf(f, "%ld", &kb) != 1)
            kb = 0;
        fclose(f);
    }
    return kb > 0 && kb < 1024L * 1024 ? kb * 1024 : 0;
#else
    (void)device;
    return 0;
#endif
}

static madrip_drive *drive_open_in(madrip_ctx *ctx, const char *device,
                                   madrip_error *err)
{
    if (!ctx) {
        madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT, "no context");
        return NULL;
    }
    if (device && !*device)
        device = NULL; /* the default drive, named as libcdio names it */

    /* libcdio does not say why it failed, but leaves errno (or on
     * Windows, for a drive, GetLastError()) as the call that did. */
    errno = 0;
#ifdef _WIN32
    SetLastError(ERROR_SUCCESS);
#endif
    CdIo_t *cdio = open_cdio(device);
    if (!cdio) {
        int error = madrip_system_error();
        if (!device)
            madrip_set_error(err, MADRIP_ERR_OPEN, "no CD drive found");
        else if (error)
            madrip_set_error(err, madrip_errno_status(error, MADRIP_ERR_OPEN),
                             "cannot open \"%s\": %s", device,
                             MADRIP_STRERROR(error));
        else
            madrip_set_error(err, MADRIP_ERR_OPEN, "cannot open \"%s\"",
                             device);
        return NULL;
    }

    madrip_drive *d = calloc(1, sizeof(*d));
    if (d) {
        if (device) {
            d->device = madrip_strdup(device);
        } else {
            char *def = cdio_get_default_device(cdio);
            d->device = madrip_strdup(def ? def : "");
            cdio_free(def);
        }
    }
    if (!d || !d->device) {
        free(d);
        cdio_destroy(cdio);
        madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
        return NULL;
    }

    d->ctx = ctx;
    d->cdio = cdio;
    switch (cdio_get_driver_id(cdio)) {
    case DRIVER_BINCUE:
    case DRIVER_CDRDAO:
    case DRIVER_NRG:
        d->is_image = true;
        break;
    default:
        d->is_image = false;
        break;
    }
    madrip_drive_flaky_init(d);
    if (!d->is_image && (d->system_max = system_max_bytes(d->device)) &&
        d->system_max < (long)MADRIP_DEFAULT_READ_SECTORS * MADRIP_SECTOR_BYTES)
        madrip_log(ctx, MADRIP_LOG_INFO,
                   "%s: the system passes the drive at most %ld bytes in one "
                   "command: reading %ld sectors at a time",
                   d->device, d->system_max,
                   d->system_max / MADRIP_SECTOR_BYTES);

    /* Whether it gives C2 error pointers, as its capabilities page says:
     * a read of them that fails says otherwise later. */
    if (!d->is_image) {
        cdio_drive_read_cap_t rd = 0;
        cdio_drive_write_cap_t wr = 0;
        cdio_drive_misc_cap_t misc = 0;
        cdio_get_drive_cap(d->cdio, &rd, &wr, &misc);
        d->c2 = rd != CDIO_DRIVE_CAP_ERROR && (rd & CDIO_DRIVE_CAP_READ_C2_ERRS)
                    ? 1
                    : -1;
    }
    madrip_clear_error(err);
    return d;
}

madrip_drive *madrip_drive_open(madrip_ctx *ctx, const char *device,
                                madrip_error *err)
{
    madrip_ctx *saved = madrip_use_ctx(ctx);
    madrip_drive *result = drive_open_in(ctx, device, err);
    madrip_restore_ctx(saved);
    return result;
}

static void drive_close_in(madrip_drive *drive)
{
    if (!drive)
        return;
    if (drive->cdda)
        cdio_cddap_close_no_free_cdio(drive->cdda);
    cdio_destroy(drive->cdio);
    if (drive->flaky)
        free(drive->flaky->done);
    free(drive->flaky);
    free(drive->device);
    free(drive);
}

void madrip_drive_close(madrip_drive *drive)
{
    madrip_ctx *saved = madrip_use_ctx(drive ? drive->ctx : NULL);
    drive_close_in(drive);
    madrip_restore_ctx(saved);
}

madrip_status madrip_drive_eject(madrip_ctx *ctx, const char *device,
                                 madrip_error *err)
{
    madrip_error e;
    madrip_drive *d = madrip_drive_open(ctx, device, &e);
    if (!d)
        return madrip_error_forward(err, &e);
    madrip_status st;
    if (d->is_image) {
        st = madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                              "%s is a disc image: it has no tray", d->device);
        madrip_drive_close(d);
        return st;
    }
    /* libcdio closes the drive as it ejects it. */
    CdIo_t *cdio = d->cdio;
    d->cdio = NULL;
    driver_return_code_t r = cdio_eject_media(&cdio);
    if (cdio)
        cdio_destroy(cdio);
    st = r == DRIVER_OP_SUCCESS
             ? MADRIP_OK
             : madrip_set_error(err, MADRIP_ERR_OPEN, "%s: cannot eject: %s",
                                d->device, cdio_driver_errmsg(r));
    madrip_drive_close(d);
    if (st == MADRIP_OK)
        madrip_clear_error(err);
    return st;
}

const char *madrip_drive_device(const madrip_drive *drive)
{
    return drive ? drive->device : NULL;
}

static madrip_status drive_set_speed_in(madrip_drive *drive, int speed,
                                        madrip_error *err)
{
    if (!drive || speed < 0)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no drive, or a speed below 0");
    if (drive->is_image)
        return madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                                "%s: a disc image has no speed", drive->device);
    /* 0 is the fastest to Linux's CDROM_SELECT_SPEED, and to libcdio's
     * MMC SET CD SPEED (0xFFFF). */
    driver_return_code_t rc = cdio_set_speed(drive->cdio, speed);
    if (rc == DRIVER_OP_UNSUPPORTED || rc == DRIVER_OP_NOT_PERMITTED)
        return madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                                "%s: cannot set the read speed", drive->device);
    if (rc != DRIVER_OP_SUCCESS)
        return madrip_set_error(err, MADRIP_ERR_READ,
                                "%s: the drive refused the read speed %s%d",
                                drive->device, speed ? "" : "max ", speed);
    madrip_clear_error(err);
    return MADRIP_OK;
}

madrip_status madrip_drive_set_speed(madrip_drive *drive, int speed,
                                     madrip_error *err)
{
    madrip_ctx *saved = madrip_use_ctx(drive ? drive->ctx : NULL);
    madrip_status ret = drive_set_speed_in(drive, speed, err);
    madrip_restore_ctx(saved);
    return ret;
}

madrip_status madrip_drive_set_max_read(madrip_drive *drive, int sectors,
                                        madrip_error *err)
{
    if (!drive || sectors < 0 || sectors > MADRIP_MAX_READ_SECTORS ||
        (sectors > 0 && sectors < MADRIP_MIN_READ_SECTORS))
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no drive, or not %d to %d sectors a read",
                                MADRIP_MIN_READ_SECTORS,
                                MADRIP_MAX_READ_SECTORS);
    if (drive->system_max &&
        (long)sectors * MADRIP_SECTOR_BYTES > drive->system_max)
        return madrip_set_error(
            err, MADRIP_ERR_INVALID_ARGUMENT,
            "%s: %d sectors (%ld bytes) is more than the system passes the "
            "drive in one command, %ld bytes: %ld sectors at most",
            drive->device, sectors, (long)sectors * MADRIP_SECTOR_BYTES,
            drive->system_max, drive->system_max / MADRIP_SECTOR_BYTES);
    drive->max_read = sectors;
    madrip_clear_error(err);
    return MADRIP_OK;
}

int madrip_drive_get_max_read(const madrip_drive *drive)
{
    int most = drive && drive->max_read > 0 ? drive->max_read
                                            : MADRIP_DEFAULT_READ_SECTORS;
    if (drive && drive->system_max &&
        (long)most * MADRIP_SECTOR_BYTES > drive->system_max)
        most = (int)(drive->system_max / MADRIP_SECTOR_BYTES);
    if (drive && drive->fallback && most > drive->fallback)
        most = drive->fallback;
    return most > 0 ? most : 1;
}

int madrip_drive_chunk(const madrip_drive *drive, int chunk, int sector_bytes)
{
    int n = chunk;
    if (drive && drive->max_read > 0) /* as many bytes as that much audio */
        n = (int)((long)drive->max_read * MADRIP_SECTOR_BYTES / sector_bytes);
    if (drive && drive->system_max &&
        (long)n * sector_bytes > drive->system_max)
        n = (int)(drive->system_max / sector_bytes);
    if (drive && drive->fallback &&
        (long)n * sector_bytes > (long)drive->fallback * MADRIP_SECTOR_BYTES)
        n = (int)((long)drive->fallback * MADRIP_SECTOR_BYTES / sector_bytes);
    return n > 0 ? n : 1;
}

bool madrip_drive_is_image(const madrip_drive *drive)
{
    return drive && drive->is_image;
}

static void copy_field(char *dst, size_t size, const char *src)
{
    size_t n = strlen(src);
    if (n >= size)
        n = size - 1;
    /* The drive pads the fields with spaces. */
    while (n > 0 && src[n - 1] == ' ')
        n--;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

bool madrip_drive_info_name(const madrip_drive_info *info, char *name,
                            size_t size)
{
    if (!info || !name || size == 0)
        return false;
    size_t n = 0, named = 0;
    for (int part = 0; part < 2; part++) {
        const char *p = part ? info->model : info->vendor;
        bool gap = named > 0; /* a '_' due before the next one kept */
        for (; *p; p++) {
            unsigned char c = (unsigned char)*p;
            if (c < 0x80 && (isalnum(c) || c == '-')) {
                if (gap && n + 1 < size)
                    name[n++] = '_';
                gap = false;
                if (n + 1 >= size)
                    return false;
                name[n++] = (char)c;
                named++;
            } else {
                gap = named > 0;
            }
        }
    }
    name[n] = '\0';
    return named > 0;
}

static madrip_status drive_get_info_in(madrip_drive *drive,
                                       madrip_drive_info *info,
                                       madrip_error *err)
{
    if (!drive || !info)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no drive or no place for its information");
    memset(info, 0, sizeof(*info));
    if (drive->is_image) {
        madrip_clear_error(err);
        return MADRIP_OK;
    }

    cdio_hwinfo_t hw;
    if (!cdio_get_hwinfo(drive->cdio, &hw))
        return madrip_set_error(err, MADRIP_ERR_READ,
                                "%s did not identify itself", drive->device);
    copy_field(info->vendor, sizeof(info->vendor), hw.psz_vendor);
    copy_field(info->model, sizeof(info->model), hw.psz_model);
    copy_field(info->revision, sizeof(info->revision), hw.psz_revision);
    madrip_clear_error(err);
    return MADRIP_OK;
}

madrip_status madrip_drive_get_info(madrip_drive *drive,
                                    madrip_drive_info *info, madrip_error *err)
{
    madrip_ctx *saved = madrip_use_ctx(drive ? drive->ctx : NULL);
    madrip_status ret = drive_get_info_in(drive, info, err);
    madrip_restore_ctx(saved);
    return ret;
}
