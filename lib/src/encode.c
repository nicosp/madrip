/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdlib.h>
#include <string.h>

#include "codecs.h"
#include "encoder.h"
#include "pcm_private.h"
#include <madrip/core.h>
#include <madrip/tags.h>
#include <madrip/encode.h>

/* --------------------------------------------------------------------- */

struct madrip_output {
    struct encoder_entry encoder; /* the context's when it was made */
    void *settings;
    madrip_picture picture; /* data and mime are ours; size 0: none */
    unsigned char *picture_data;
    char *picture_mime;
};

/* An entry's settings, its stream, and what it does with them: a
 * built-in encoder's or a program's. */
static size_t settings_size(const struct encoder_entry *e)
{
    return e->cls ? e->cls->settings_size : e->builtin->settings_size;
}

static size_t stream_size(const struct encoder_entry *e)
{
    return e->cls ? e->cls->stream_size : e->builtin->stream_size;
}

madrip_output *madrip_output_new(madrip_ctx *ctx, const char *encoder,
                                 madrip_error *err)
{
    const struct encoder_entry *e = codecs_encoder(ctx, encoder);
    if (!e) {
        madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_E_UNKNOWN_FORMAT,
                    N_("unknown format \"%s\""), encoder ? encoder : "");
        return NULL;
    }
    if (!e->info.available) {
        madrip_fail(err, MADRIP_ERR_UNSUPPORTED, MADRIP_E_BUILT_WITHOUT,
                    N_("%s needs %s, and this madrip was built without it"),
                    e->info.name, e->info.library);
        return NULL;
    }

    madrip_output *o = calloc(1, sizeof(*o));
    if (o && settings_size(e) && !(o->settings = calloc(1, settings_size(e)))) {
        free(o);
        o = NULL;
    }
    if (!o) {
        madrip_fail_memory(err);
        return NULL;
    }
    o->encoder = *e;
    if (e->cls && e->cls->init)
        e->cls->init(o->settings, e->cls->data);
    else if (!e->cls && e->builtin->init)
        e->builtin->init(o->settings);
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
        return madrip_fail_arguments(err, __func__);
    unsigned char *data = NULL;
    char *mime = NULL;
    if (picture && picture->size) {
        if (!picture->data || !picture->mime)
            return madrip_fail_arguments(err, __func__);
        data = malloc(picture->size);
        mime = madrip_strdup(picture->mime);
        if (!data || !mime) {
            free(data);
            free(mime);
            return madrip_fail_memory(err);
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
    return output ? &output->encoder.info : NULL;
}

madrip_status madrip_output_set_option(madrip_output *output, const char *name,
                                       const char *value, madrip_error *err)
{
    if (!output || !name || !value)
        return madrip_fail_arguments(err, __func__);
    const struct encoder_entry *e = &output->encoder;
    madrip_status (*set)(void *, const char *, const char *, madrip_error *) =
        e->cls ? e->cls->set_option : e->builtin->set_option;
    if (!set)
        return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                           MADRIP_E_OPTION_UNKNOWN,
                           N_("%s has no option \"%s\""), e->info.name, name);
    madrip_clear_error(err);
    madrip_status st = set(output->settings, name, value, err);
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
        return madrip_fail_arguments(err, __func__);
    const struct encoder_entry *e = &output->encoder;
    madrip_status (*update)(const void *, const char *, const madrip_tags *,
                            const madrip_picture *, madrip_error *) =
        e->cls ? e->cls->update_tags : e->builtin->update_tags;
    madrip_status st = MADRIP_OK;
    madrip_clear_error(err);
    if (update && strcmp(path, "-") != 0)
        st = update(output->settings, path, tags, picture_of(output), err);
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
    madrip_file io; /* a program's encoder writes with it */
};

static void stream_close(struct stream *s)
{
    const struct encoder_entry *e = &s->output->encoder;
    if (e->cls ? e->cls->close != NULL : e->builtin->close != NULL) {
        if (e->cls)
            e->cls->close(s->state);
        else
            e->builtin->close(s->state);
    }
}

struct madrip_writer {
    size_t count;
    struct stream *streams;
    madrip_error error;
    madrip_cancel_cb cancel; /* madrip_writer_set_cancel()'s */
    void *cancel_data;
};

static void close_streams(madrip_writer *w, bool remove_files)
{
    for (size_t i = 0; i < w->count; i++) {
        struct stream *s = &w->streams[i];
        /* Built-in encoders release what a failed open left; a program's
         * is closed only once opened. */
        if (s->state && (s->opened || !s->output->encoder.cls))
            stream_close(s);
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
        madrip_fail_arguments(err, __func__);
        return NULL;
    }

    size_t on_stdout = 0;
    for (size_t i = 0; i < count; i++) {
        if (!outputs[i] || !paths[i]) {
            madrip_fail_arguments(err, __func__);
            return NULL;
        }
        on_stdout += strcmp(paths[i], "-") == 0;
    }
    if (on_stdout > 1) {
        madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_E_STDOUT_ONE,
                    N_("standard output takes one format"));
        return NULL;
    }

    madrip_writer *w = calloc(1, sizeof(*w));
    if (w && !(w->streams = calloc(count, sizeof(*w->streams)))) {
        free(w);
        w = NULL;
    }
    if (!w) {
        madrip_fail_memory(err);
        return NULL;
    }
    w->count = count;

    madrip_status st = MADRIP_OK;
    for (size_t i = 0; i < count && st == MADRIP_OK; i++) {
        struct stream *s = &w->streams[i];
        const struct encoder_entry *e = &outputs[i]->encoder;
        s->output = outputs[i];
        s->is_stdout = strcmp(paths[i], "-") == 0;
        /* A state even of size 0, so that close is called. */
        size_t size = stream_size(e) ? stream_size(e) : 1;
        if (!(s->path = madrip_strdup(paths[i])) ||
            !(s->state = calloc(1, size))) {
            st = madrip_fail_memory(err);
            break;
        }
        /* Read too: ALAC's writer reads back what it wrote. */
        s->file = s->is_stdout ? stdout : madrip_fopen(paths[i], "w+b");
        if (!s->file) {
            st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_CREATE,
                                  N_("%s: cannot create"), paths[i]);
            break;
        }
        if (e->cls) {
            s->io.f = s->file;
            s->io.path = s->path;
            s->io.is_stdout = s->is_stdout;
            s->io.writer = w;
            madrip_clear_error(err);
            st = e->cls->open(s->state, outputs[i]->settings, &s->io, tags,
                              picture_of(outputs[i]), frames, err);
        } else {
            st = e->builtin->open(s->state, outputs[i]->settings, s->file, tags,
                                  picture_of(outputs[i]), frames, err);
        }
        s->opened = st == MADRIP_OK;
    }

    if (st != MADRIP_OK) {
        close_streams(w, true);
        return NULL;
    }
    madrip_clear_error(err);
    return w;
}

void madrip_writer_set_cancel(madrip_writer *writer, madrip_cancel_cb cancel,
                              void *cancel_data)
{
    if (writer) {
        writer->cancel = cancel;
        writer->cancel_data = cancel_data;
    }
}

bool madrip_file_cancelled(const madrip_file *file)
{
    const madrip_writer *w = file ? file->writer : NULL;
    return w && w->cancel && w->cancel(w->cancel_data);
}

madrip_status madrip_writer_feed(madrip_writer *w, const int16_t *samples,
                                 size_t frames, madrip_error *err)
{
    for (size_t i = 0; i < w->count; i++) {
        struct stream *s = &w->streams[i];
        const struct encoder_entry *e = &s->output->encoder;
        madrip_clear_error(&w->error);
        madrip_status st =
            e->cls ? e->cls->write(s->state, samples, frames, &w->error)
                   : e->builtin->write(s->state, samples, frames, &w->error);
        if (st != MADRIP_OK)
            return madrip_error_forward(err, &w->error);
    }
    return MADRIP_OK;
}

madrip_status madrip_writer_sink(void *callback_data, const int16_t *samples,
                                 size_t frames, madrip_error *err)
{
    return madrip_writer_feed(callback_data, samples, frames, err);
}

madrip_status madrip_writer_finish(madrip_writer *writer, madrip_error *err)
{
    if (!writer)
        return madrip_fail_arguments(err, __func__);
    madrip_status st = MADRIP_OK;
    for (size_t i = 0; i < writer->count; i++) {
        struct stream *s = &writer->streams[i];
        madrip_error e;
        const struct encoder_entry *en = &s->output->encoder;
        madrip_clear_error(&e);
        madrip_status r = en->cls ? en->cls->finish(s->state, &e)
                                  : en->builtin->finish(s->state, &e);
        if (r == MADRIP_OK &&
            (s->is_stdout ? fflush(s->file) : ferror(s->file))) {
            r = madrip_fail(&e, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                            N_("%s: cannot write"), s->path);
        }
        if (r == MADRIP_OK && !s->is_stdout) {
            int closed = fclose(s->file);
            s->file = NULL;
            if (closed != 0)
                r = madrip_fail_file(&e, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                                     N_("%s: cannot write"), s->path);
        }
        if (r != MADRIP_OK && st == MADRIP_OK) {
            st = r;
            if (err)
                *err = e;
        }
    }
    /* A file that failed is incomplete: remove it, keep the others; but
     * none of a track given up. */
    for (size_t i = 0; st != MADRIP_OK && i < writer->count; i++) {
        struct stream *s = &writer->streams[i];
        if (!s->file && st == MADRIP_ERR_CANCELLED)
            madrip_remove(s->path);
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

madrip_status madrip_tee_sink(void *opaque, const int16_t *samples,
                              size_t frames, madrip_error *err)
{
    madrip_tee *tee = opaque;
    for (size_t i = 0; i < tee->count; i++) {
        madrip_status st = madrip_pcm_feed(
            tee->sinks[i].sink, tee->sinks[i].sink_data, samples, frames, err);
        if (st != MADRIP_OK)
            return st;
    }
    return MADRIP_OK;
}
