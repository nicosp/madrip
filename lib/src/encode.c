/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdlib.h>
#include <string.h>

#include "encoder.h"
#include "pcm_private.h"
#include <madrip/core.h>
#include <madrip/tags.h>
#include <madrip/encode.h>

/* The formats this build left out: known, so that asking for one says
 * why it cannot be had. */
#ifndef MADRIP_HAVE_FLAC
static const madrip_encoder flac_missing = {.info = {MADRIP_INFO_FLAC}};
#define madrip_encoder_flac flac_missing
#endif
#ifndef MADRIP_HAVE_MP3
static const madrip_encoder mp3_missing = {.info = {MADRIP_INFO_MP3}};
#define madrip_encoder_mp3 mp3_missing
#endif
#ifndef MADRIP_HAVE_OPUS
static const madrip_encoder opus_missing = {.info = {MADRIP_INFO_OPUS}};
#define madrip_encoder_opus opus_missing
#endif

#ifndef MADRIP_HAVE_WAVPACK
static const madrip_encoder wavpack_missing = {.info = {MADRIP_INFO_WAVPACK}};
#define madrip_encoder_wavpack wavpack_missing
#endif

static const madrip_encoder *const encoders[] = {
    &madrip_encoder_flac, &madrip_encoder_opus,    &madrip_encoder_mp3,
    &madrip_encoder_alac, &madrip_encoder_wavpack, &madrip_encoder_wav,
    &madrip_encoder_aiff, &madrip_encoder_pcm,
};

#define ENCODER_COUNT (sizeof(encoders) / sizeof(encoders[0]))

const madrip_encoder_info *madrip_encoder_get(size_t index)
{
    return index < ENCODER_COUNT ? &encoders[index]->info : NULL;
}

static const madrip_encoder *find(const char *name)
{
    for (size_t i = 0; name && i < ENCODER_COUNT; i++)
        if (strcmp(encoders[i]->info.name, name) == 0)
            return encoders[i];
    return NULL;
}

const madrip_encoder_info *madrip_encoder_find(const char *name)
{
    const madrip_encoder *e = find(name);
    return e ? &e->info : NULL;
}

/* --------------------------------------------------------------------- */

struct madrip_output {
    const madrip_encoder *encoder;
    void *settings;
    madrip_picture picture; /* data and mime are ours; size 0: none */
    unsigned char *picture_data;
    char *picture_mime;
};

madrip_output *madrip_output_new(const char *encoder, madrip_error *err)
{
    const madrip_encoder *e = find(encoder);
    if (!e) {
        madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                         "unknown format \"%s\"", encoder ? encoder : "");
        return NULL;
    }
    if (!e->info.available) {
        madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                         "this madrip was built without %s, which the %s "
                         "format needs",
                         e->info.library, e->info.name);
        return NULL;
    }

    madrip_output *o = calloc(1, sizeof(*o));
    if (o && e->settings_size && !(o->settings = calloc(1, e->settings_size))) {
        free(o);
        o = NULL;
    }
    if (!o) {
        madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
        return NULL;
    }
    o->encoder = e;
    if (e->init)
        e->init(o->settings);
    madrip_clear_error(err);
    return o;
}

void madrip_output_free(madrip_output *output)
{
    if (!output)
        return;
    free(output->settings);
    free(output->picture_data);
    free(output->picture_mime);
    free(output);
}

static const madrip_picture *picture_of(const madrip_output *output)
{
    return output->picture.size ? &output->picture : NULL;
}

madrip_status madrip_output_set_picture(madrip_output *output,
                                        const madrip_picture *picture,
                                        madrip_error *err)
{
    if (!output)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no output");
    unsigned char *data = NULL;
    char *mime = NULL;
    if (picture && picture->size) {
        if (!picture->data || !picture->mime)
            return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                    "a picture without data or type");
        data = malloc(picture->size);
        mime = madrip_strdup(picture->mime);
        if (!data || !mime) {
            free(data);
            free(mime);
            return madrip_set_error(err, MADRIP_ERR_NO_MEMORY,
                                    "out of memory");
        }
        memcpy(data, picture->data, picture->size);
    }
    free(output->picture_data);
    free(output->picture_mime);
    output->picture_data = data;
    output->picture_mime = mime;
    memset(&output->picture, 0, sizeof(output->picture));
    if (data) {
        output->picture = *picture;
        output->picture.data = data;
        output->picture.mime = mime;
    }
    madrip_clear_error(err);
    return MADRIP_OK;
}

const madrip_encoder_info *madrip_output_encoder(const madrip_output *output)
{
    return output ? &output->encoder->info : NULL;
}

madrip_status madrip_output_set_option(madrip_output *output,
                                       const char *name, const char *value,
                                       madrip_error *err)
{
    if (!output || !name || !value)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no output, option or value");
    if (!output->encoder->set_option)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "%s has no options",
                                output->encoder->info.name);
    madrip_status st = output->encoder->set_option(output->settings, name,
                                                   value, err);
    if (st == MADRIP_OK)
        madrip_clear_error(err);
    return st;
}

madrip_status madrip_output_update_tags(const madrip_output *output,
                                        const char *path,
                                        const madrip_tags *tags,
                                        madrip_error *err)
{
    if (!output || !path || !tags)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no output, path or tags");
    madrip_status st = MADRIP_OK;
    if (output->encoder->update_tags && strcmp(path, "-") != 0)
        st = output->encoder->update_tags(output->settings, path, tags,
                                          picture_of(output), err);
    if (st == MADRIP_OK)
        madrip_clear_error(err);
    return st;
}

/* --------------------------------------------------------------------- */

struct stream {
    const madrip_output *output;
    char *path;
    FILE *file;
    bool is_stdout;
    bool opened; /* the encoder's open succeeded */
    void *state;
};

struct madrip_writer {
    size_t count;
    struct stream *streams;
    madrip_error error;
};

static void close_streams(madrip_writer *w, bool remove_files)
{
    for (size_t i = 0; i < w->count; i++) {
        struct stream *s = &w->streams[i];
        if (s->state && s->output->encoder->close)
            s->output->encoder->close(s->state);
        free(s->state);
        if (s->file && !s->is_stdout)
            fclose(s->file);
        if (remove_files && s->file && !s->is_stdout)
            madrip_remove(s->path);
        free(s->path);
    }
    free(w->streams);
    free(w);
}

madrip_writer *madrip_writer_open(size_t count, madrip_output *const *outputs,
                                  const char *const *paths,
                                  const madrip_tags *tags, uint64_t frames,
                                  madrip_error *err)
{
    if (!count || !outputs || !paths) {
        madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                         "no outputs to write");
        return NULL;
    }

    size_t on_stdout = 0;
    for (size_t i = 0; i < count; i++) {
        if (!outputs[i] || !paths[i]) {
            madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                             "output %lu has no format or path",
                             (unsigned long)i);
            return NULL;
        }
        on_stdout += strcmp(paths[i], "-") == 0;
    }
    if (on_stdout > 1) {
        madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                         "only one output can go to standard output");
        return NULL;
    }

    madrip_writer *w = calloc(1, sizeof(*w));
    if (w && !(w->streams = calloc(count, sizeof(*w->streams)))) {
        free(w);
        w = NULL;
    }
    if (!w) {
        madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
        return NULL;
    }
    w->count = count;

    madrip_status st = MADRIP_OK;
    for (size_t i = 0; i < count && st == MADRIP_OK; i++) {
        struct stream *s = &w->streams[i];
        const madrip_encoder *e = outputs[i]->encoder;
        s->output = outputs[i];
        s->is_stdout = strcmp(paths[i], "-") == 0;
        if (!(s->path = madrip_strdup(paths[i])) ||
            (e->stream_size && !(s->state = calloc(1, e->stream_size)))) {
            st = madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
            break;
        }
        /* Read too: ALAC's writer reads back what it wrote. */
        s->file = s->is_stdout ? stdout : madrip_fopen(paths[i], "w+b");
        if (!s->file) {
            st = madrip_file_error(err, MADRIP_ERR_WRITE, paths[i],
                                   "cannot create");
            break;
        }
        st = e->open(s->state, outputs[i]->settings, s->file, tags,
                     picture_of(outputs[i]), frames, err);
        s->opened = st == MADRIP_OK;
    }

    if (st != MADRIP_OK) {
        close_streams(w, true);
        return NULL;
    }
    madrip_clear_error(err);
    return w;
}

int madrip_writer_sink(void *opaque, const int16_t *samples, size_t frames)
{
    madrip_writer *w = opaque;
    for (size_t i = 0; i < w->count; i++) {
        struct stream *s = &w->streams[i];
        if (s->output->encoder->write(s->state, samples, frames, &w->error) !=
            MADRIP_OK)
            return -1;
    }
    return 0;
}

madrip_status madrip_writer_error(const madrip_writer *writer,
                                  madrip_error *err)
{
    if (!writer)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no writer");
    if (err)
        *err = writer->error;
    return writer->error.status;
}

madrip_status madrip_writer_finish(madrip_writer *writer, madrip_error *err)
{
    if (!writer)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no writer");
    madrip_status st = MADRIP_OK;
    for (size_t i = 0; i < writer->count; i++) {
        struct stream *s = &writer->streams[i];
        madrip_error e;
        madrip_status r = s->output->encoder->finish(s->state, &e);
        if (r == MADRIP_OK && (s->is_stdout ? fflush(s->file)
                                            : ferror(s->file))) {
            r = madrip_set_error(&e, MADRIP_ERR_WRITE, "%s: cannot write",
                                 s->path);
        }
        if (r == MADRIP_OK && !s->is_stdout) {
            int closed = fclose(s->file);
            s->file = NULL;
            if (closed != 0)
                r = madrip_set_error(&e, MADRIP_ERR_WRITE, "%s: cannot write",
                                     s->path);
        }
        if (r != MADRIP_OK && st == MADRIP_OK) {
            st = r;
            if (err)
                *err = e;
        }
    }
    /* A file that failed is incomplete: remove it, keep the others. */
    for (size_t i = 0; st != MADRIP_OK && i < writer->count; i++) {
        struct stream *s = &writer->streams[i];
        if (s->file && !s->is_stdout) {
            fclose(s->file);
            s->file = NULL;
            madrip_remove(s->path);
        }
    }
    close_streams(writer, false);
    if (st == MADRIP_OK)
        madrip_clear_error(err);
    return st;
}

void madrip_writer_abort(madrip_writer *writer)
{
    if (!writer)
        return;
    /* The finished files are removed too: an aborted track is not one. */
    for (size_t i = 0; i < writer->count; i++) {
        struct stream *s = &writer->streams[i];
        if (!s->file && !s->is_stdout)
            madrip_remove(s->path);
    }
    close_streams(writer, true);
}

/* --------------------------------------------------------------------- */

void madrip_tee_init(madrip_tee *tee)
{
    if (tee)
        memset(tee, 0, sizeof(*tee));
}

bool madrip_tee_add(madrip_tee *tee, madrip_pcm_sink sink, void *sink_data)
{
    if (!tee || !sink || tee->count >= TEE_MAX)
        return false;
    tee->sinks[tee->count].sink = sink;
    tee->sinks[tee->count].sink_data = sink_data;
    tee->count++;
    return true;
}

int madrip_tee_sink(void *opaque, const int16_t *samples, size_t frames)
{
    madrip_tee *tee = opaque;
    for (size_t i = 0; i < tee->count; i++) {
        int r = tee->sinks[i].sink(tee->sinks[i].sink_data, samples, frames);
        if (r != 0)
            return r;
    }
    return 0;
}
