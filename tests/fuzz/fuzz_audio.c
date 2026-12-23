/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A rip's audio files as madrip verify and madrip repair read them: WAV,
 * AIFF, FLAC, ALAC and WavPack, told apart by how they start; and, as a
 * repair does for a file encoded again, their settings and tags.
 */

#include <stdbool.h>
#include <stdio.h>

#include "fuzz.h"

#include "compat.h"
#include "encoder.h"
#include "mp4tags.h"
#include "ripfiles.h"
#ifdef MADRIP_HAVE_WAVPACK
#include "wvpack.h"
#endif

#ifdef _WIN32
#include <process.h>
#define getpid _getpid
#else
#include <unistd.h>
#endif

static bool write_input(const char *path, const uint8_t *data, size_t size)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        return false;
    bool ok = fwrite(data, 1, size, f) == size;
    return fclose(f) == 0 && ok;
}

/* No more than a few seconds: a small file can say it holds hours. */
#define MAX_FRAMES (1u << 19)

struct sum {
    uint64_t frames;
    unsigned value;
};

static madrip_status take(void *opaque, const int16_t *samples, size_t frames,
                          madrip_error *err)
{
    struct sum *s = opaque;
    (void)err;
    for (size_t i = 0; i < frames * 2; i++) /* each one read */
        s->value += (uint16_t)samples[i];
    s->frames += frames;
    return s->frames > MAX_FRAMES ? MADRIP_ERR_CANCELLED : MADRIP_OK;
}

/* The input's tags into a copy of itself. */
static void copy_tags(const char *path, const uint8_t *data, size_t size)
{
    char to_path[64];
    snprintf(to_path, sizeof(to_path), "fuzz-audio-%d.to", (int)getpid());
    if (!write_input(to_path, data, size))
        return;
    madrip_error err;
    FILE *to = fopen(to_path, "r+b"), *from = fopen(path, "rb");
    if (to && from)
        madrip_mp4_copy_tags(from, path, to, to_path, &err);
#ifdef MADRIP_HAVE_WAVPACK
    if (to)
        madrip_wavpack_copy_tags(path, to, to_path, &err);
#endif
    if (from)
        fclose(from);
    if (to)
        fclose(to);
    remove(to_path);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    char path[64];
    snprintf(path, sizeof(path), "fuzz-audio-%d.in", (int)getpid());
    if (!write_input(path, data, size))
        return 0;
    struct cue_file cf = {.path = path, .type = "WAVE", .has_audio = true};
    struct sum sum = {0, 0};
    madrip_error err;
    if (ripfiles_probe(NULL, &cf, &err) == MADRIP_OK &&
        ripfiles_read_file(&cf, take, &sum, &err) == MADRIP_OK &&
        sum.frames != cf.frames)
        abort(); /* read whole, and not as long as it said */
#ifdef MADRIP_HAVE_WAVPACK
    void *settings = calloc(1, madrip_encoder_wavpack.settings_size);
    if (settings) {
        madrip_encoder_wavpack.init(settings);
        madrip_wavpack_settings_of(path, settings, &err);
    }
    free(settings);
#endif
    copy_tags(path, data, size);
    remove(path);
    return 0;
}
