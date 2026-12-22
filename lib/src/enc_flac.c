/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * FLAC, with libFLAC.  The encoder verifies what it writes by decoding it
 * again, and leaves padding so that tags known only after the track
 * (ReplayGain) are written without rewriting the audio.
 */

#include <stdlib.h>
#include <string.h>

#include <FLAC/metadata.h>
#include <FLAC/stream_encoder.h>

#include "encoder.h"
#include <madrip/core.h>
#include <madrip/tags.h>
#include <madrip/encode.h>

typedef struct flac_settings {
    long compression_level;
    long padding;
    bool verify;
} flac_settings;

static void flac_init(void *settings)
{
    flac_settings *s = settings;
    s->compression_level = 8;
    s->padding = 8192;
    s->verify = true;
}

static madrip_status flac_set_option(void *settings, const char *name,
                                     const char *value, madrip_error *err)
{
    flac_settings *s = settings;
    if (strcmp(name, "compression-level") == 0) {
        if (madrip_parse_int(value, 0, 8, &s->compression_level))
            return MADRIP_OK;
        return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                           MADRIP_E_OPTION_RANGE,
                           N_("%s: %s is %d to %d, not \"%s\""), "flac",
                           "compression-level", 0, 8, value);
    }
    if (strcmp(name, "padding") == 0) {
        if (madrip_parse_int(value, 0, 1 << 24, &s->padding))
            return MADRIP_OK;
        return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                           MADRIP_E_OPTION_RANGE,
                           N_("%s: %s is %d to %d, not \"%s\""), "flac",
                           "padding", 0, 16777216, value);
    }
    if (strcmp(name, "verify") == 0) {
        if (madrip_parse_bool(value, &s->verify))
            return MADRIP_OK;
        return madrip_fail(
            err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_E_OPTION_BOOL,
            N_("%s: %s is true or false, not \"%s\""), "flac", "verify", value);
    }
    return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                       MADRIP_E_OPTION_UNKNOWN, N_("%s has no option \"%s\""),
                       "flac", name);
}

/* --------------------------------------------------------------------- */

#define BUF_FRAMES 4096

typedef struct flac_stream {
    FLAC__StreamEncoder *encoder;
    FLAC__StreamMetadata *metadata[3];
    unsigned metadata_count;
    FILE *file;
    FLAC__int32 buf[BUF_FRAMES * MADRIP_CHANNELS];
} flac_stream;

static FLAC__StreamEncoderWriteStatus write_cb(const FLAC__StreamEncoder *e,
                                               const FLAC__byte buffer[],
                                               size_t bytes, uint32_t samples,
                                               uint32_t frame, void *client)
{
    (void)e;
    (void)samples;
    (void)frame;
    flac_stream *s = client;
    return fwrite(buffer, 1, bytes, s->file) == bytes
               ? FLAC__STREAM_ENCODER_WRITE_STATUS_OK
               : FLAC__STREAM_ENCODER_WRITE_STATUS_FATAL_ERROR;
}

static FLAC__StreamEncoderSeekStatus seek_cb(const FLAC__StreamEncoder *e,
                                             FLAC__uint64 offset, void *client)
{
    (void)e;
    flac_stream *s = client;
    return madrip_fseek64(s->file, (int64_t)offset, SEEK_SET) == 0
               ? FLAC__STREAM_ENCODER_SEEK_STATUS_OK
               : FLAC__STREAM_ENCODER_SEEK_STATUS_ERROR;
}

static FLAC__StreamEncoderTellStatus tell_cb(const FLAC__StreamEncoder *e,
                                             FLAC__uint64 *offset, void *client)
{
    (void)e;
    flac_stream *s = client;
    int64_t pos = madrip_ftell64(s->file);
    if (pos < 0)
        return FLAC__STREAM_ENCODER_TELL_STATUS_ERROR;
    *offset = (FLAC__uint64)pos;
    return FLAC__STREAM_ENCODER_TELL_STATUS_OK;
}

/* Fill a VORBIS_COMMENT block's comments with @tags. */
static bool set_comments(FLAC__StreamMetadata *block, const madrip_tags *tags)
{
    if (!FLAC__metadata_object_vorbiscomment_resize_comments(block, 0))
        return false;
    const char *key, *value;
    for (size_t i = 0; madrip_tags_at(tags, i, &key, &value); i++) {
        FLAC__StreamMetadata_VorbisComment_Entry entry = {0, NULL};
        /* libFLAC refuses what is not UTF-8. */
        char *text = madrip_text(value, true);
        bool made =
            text &&
            FLAC__metadata_object_vorbiscomment_entry_from_name_value_pair(
                &entry, key, text);
        free(text);
        if (!made)
            return false;
        if (!FLAC__metadata_object_vorbiscomment_append_comment(block, entry,
                                                                false)) {
            free(entry.entry);
            return false;
        }
    }
    return true;
}

static const char *encoder_state(const flac_stream *s)
{
    return FLAC__StreamEncoderStateString[FLAC__stream_encoder_get_state(
        s->encoder)];
}

/* A PICTURE block of @picture, the front cover, in *out. */
static madrip_status new_picture(const madrip_picture *picture,
                                 FLAC__StreamMetadata **out, madrip_error *err)
{
    FLAC__StreamMetadata *pic =
        FLAC__metadata_object_new(FLAC__METADATA_TYPE_PICTURE);
    if (!pic)
        return madrip_fail_memory(err);
    pic->data.picture.type = FLAC__STREAM_METADATA_PICTURE_TYPE_FRONT_COVER;
    pic->data.picture.width = (uint32_t)picture->width;
    pic->data.picture.height = (uint32_t)picture->height;
    pic->data.picture.depth = (uint32_t)picture->depth;
    if (picture->size > 0xFFFFFFu - 64 ||
        !FLAC__metadata_object_picture_set_mime_type(
            pic,
            (char *)(uintptr_t)(picture->mime ? picture->mime : "image/jpeg"),
            true) ||
        !FLAC__metadata_object_picture_set_description(
            pic, (FLAC__byte *)(uintptr_t)"", true) ||
        !FLAC__metadata_object_picture_set_data(
            pic, (FLAC__byte *)(uintptr_t)picture->data,
            (FLAC__uint32)picture->size, true)) {
        FLAC__metadata_object_delete(pic);
        return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_E_PICTURE,
                           N_("%s: the picture cannot be stored"), "flac");
    }
    *out = pic;
    return MADRIP_OK;
}

static madrip_status flac_open(void *stream, const void *settings, FILE *file,
                               const madrip_tags *tags,
                               const madrip_picture *picture, uint64_t frames,
                               madrip_error *err)
{
    flac_stream *s = stream;
    const flac_settings *cfg = settings;
    s->file = file;

    if (!(s->encoder = FLAC__stream_encoder_new()))
        return madrip_fail_memory(err);

    FLAC__stream_encoder_set_channels(s->encoder, MADRIP_CHANNELS);
    FLAC__stream_encoder_set_bits_per_sample(s->encoder,
                                             MADRIP_BITS_PER_SAMPLE);
    FLAC__stream_encoder_set_sample_rate(s->encoder, MADRIP_SAMPLE_RATE);
    FLAC__stream_encoder_set_compression_level(
        s->encoder, (uint32_t)cfg->compression_level);
    FLAC__stream_encoder_set_verify(s->encoder, cfg->verify);
    if (frames)
        FLAC__stream_encoder_set_total_samples_estimate(s->encoder, frames);

    FLAC__StreamMetadata *comments =
        FLAC__metadata_object_new(FLAC__METADATA_TYPE_VORBIS_COMMENT);
    if (!comments || !set_comments(comments, tags)) {
        FLAC__metadata_object_delete(comments);
        return madrip_fail_memory(err);
    }
    s->metadata[s->metadata_count++] = comments;
    if (picture && picture->size) {
        /* The front cover, before the padding. */
        FLAC__StreamMetadata *pic = NULL;
        madrip_status st = new_picture(picture, &pic, err);
        if (st != MADRIP_OK)
            return st;
        s->metadata[s->metadata_count++] = pic;
    }
    if (cfg->padding > 0) {
        FLAC__StreamMetadata *padding =
            FLAC__metadata_object_new(FLAC__METADATA_TYPE_PADDING);
        if (!padding)
            return madrip_fail_memory(err);
        padding->length = (uint32_t)cfg->padding;
        s->metadata[s->metadata_count++] = padding;
    }
    FLAC__stream_encoder_set_metadata(s->encoder, s->metadata,
                                      s->metadata_count);

    /* Without seeking (a pipe), libFLAC leaves STREAMINFO's MD5 and
     * length as written at the start. */
    bool seekable = madrip_ftell64(file) >= 0;
    FLAC__StreamEncoderInitStatus init = FLAC__stream_encoder_init_stream(
        s->encoder, write_cb, seekable ? seek_cb : NULL,
        seekable ? tell_cb : NULL, NULL, s);
    if (init != FLAC__STREAM_ENCODER_INIT_STATUS_OK)
        return madrip_fail(err, MADRIP_ERR_WRITE, MADRIP_E_ENCODER_SAYS,
                           N_("%s: cannot encode (%s)"), "flac",
                           FLAC__StreamEncoderInitStatusString[init]);
    return MADRIP_OK;
}

static madrip_status flac_write(void *stream, const int16_t *samples,
                                size_t frames, madrip_error *err)
{
    flac_stream *s = stream;
    while (frames) {
        size_t n = frames < BUF_FRAMES ? frames : BUF_FRAMES;
        for (size_t i = 0; i < n * MADRIP_CHANNELS; i++)
            s->buf[i] = samples[i];
        if (!FLAC__stream_encoder_process_interleaved(s->encoder, s->buf,
                                                      (uint32_t)n))
            return madrip_fail(err, MADRIP_ERR_WRITE, MADRIP_E_ENCODER_SAYS,
                               N_("%s: cannot encode (%s)"), "flac",
                               encoder_state(s));
        samples += n * MADRIP_CHANNELS;
        frames -= n;
    }
    return MADRIP_OK;
}

static madrip_status flac_finish(void *stream, madrip_error *err)
{
    flac_stream *s = stream;
    if (!FLAC__stream_encoder_finish(s->encoder))
        return madrip_fail(err, MADRIP_ERR_WRITE, MADRIP_E_ENCODER_SAYS,
                           N_("%s: cannot encode (%s)"), "flac",
                           encoder_state(s));
    return MADRIP_OK;
}

static void flac_close(void *stream)
{
    flac_stream *s = stream;
    if (s->encoder)
        FLAC__stream_encoder_delete(s->encoder);
    for (unsigned i = 0; i < s->metadata_count; i++)
        FLAC__metadata_object_delete(s->metadata[i]);
}

/* --------------------------------------------------------------------- */
/* Rewriting the tags of a finished file                                 */

static size_t io_read(void *ptr, size_t size, size_t n, FLAC__IOHandle h)
{
    return fread(ptr, size, n, (FILE *)h);
}

static size_t io_write(const void *ptr, size_t size, size_t n, FLAC__IOHandle h)
{
    return fwrite(ptr, size, n, (FILE *)h);
}

static int io_seek(FLAC__IOHandle h, FLAC__int64 offset, int whence)
{
    return madrip_fseek64((FILE *)h, offset, whence);
}

static FLAC__int64 io_tell(FLAC__IOHandle h)
{
    return madrip_ftell64((FILE *)h);
}

static int io_eof(FLAC__IOHandle h)
{
    return feof((FILE *)h);
}

static const FLAC__IOCallbacks io = {
    io_read, io_write, io_seek, io_tell, io_eof, NULL,
};

static madrip_status flac_update_tags(const void *settings, const char *path,
                                      const madrip_tags *tags,
                                      const madrip_picture *picture,
                                      madrip_error *err)
{
    /* A PICTURE block stays as it was written; @picture is added to a file
     * with no front cover, such as another encoder's. */
    (void)settings;
    madrip_status st = MADRIP_OK;
    FLAC__Metadata_Chain *chain = FLAC__metadata_chain_new();
    FLAC__Metadata_Iterator *it = FLAC__metadata_iterator_new();
    FILE *f = NULL, *tmp = NULL;
    char *tmp_path = NULL;

    if (!chain || !it) {
        st = madrip_fail_memory(err);
        goto out;
    }
    if (!(f = madrip_fopen(path, "r+b"))) {
        st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_OPEN,
                              N_("%s: cannot open"), path);
        goto out;
    }
    if (!FLAC__metadata_chain_read_with_callbacks(chain, f, io)) {
        st = madrip_fail(err, MADRIP_ERR_READ, MADRIP_E_FILE_READ,
                         N_("%s: cannot read"), path);
        goto out;
    }

    /* The VORBIS_COMMENT block, or a new one after STREAMINFO. */
    FLAC__StreamMetadata *comments = NULL;
    FLAC__metadata_iterator_init(it, chain);
    do {
        if (FLAC__metadata_iterator_get_block_type(it) ==
            FLAC__METADATA_TYPE_VORBIS_COMMENT) {
            comments = FLAC__metadata_iterator_get_block(it);
            break;
        }
    } while (FLAC__metadata_iterator_next(it));
    if (!comments) {
        FLAC__metadata_iterator_init(it, chain);
        comments =
            FLAC__metadata_object_new(FLAC__METADATA_TYPE_VORBIS_COMMENT);
        if (!comments ||
            !FLAC__metadata_iterator_insert_block_after(it, comments)) {
            FLAC__metadata_object_delete(comments);
            st = madrip_fail_memory(err);
            goto out;
        }
    }
    if (!set_comments(comments, tags)) {
        st = madrip_fail_memory(err);
        goto out;
    }
    if (picture && picture->data && picture->size) {
        bool has_cover = false;
        FLAC__metadata_iterator_init(it, chain);
        do {
            FLAC__StreamMetadata *b = FLAC__metadata_iterator_get_block(it);
            if (b->type == FLAC__METADATA_TYPE_PICTURE &&
                b->data.picture.type ==
                    FLAC__STREAM_METADATA_PICTURE_TYPE_FRONT_COVER)
                has_cover = true;
        } while (!has_cover && FLAC__metadata_iterator_next(it));
        if (!has_cover) {
            /* After the comments. */
            FLAC__metadata_iterator_init(it, chain);
            while (FLAC__metadata_iterator_get_block(it) != comments &&
                   FLAC__metadata_iterator_next(it))
                ;
            FLAC__StreamMetadata *pic = NULL;
            if ((st = new_picture(picture, &pic, err)) != MADRIP_OK)
                goto out;
            if (!FLAC__metadata_iterator_insert_block_after(it, pic)) {
                FLAC__metadata_object_delete(pic);
                st = madrip_fail_memory(err);
                goto out;
            }
        }
    }

    bool ok;
    if (!FLAC__metadata_chain_check_if_tempfile_needed(chain, true)) {
        /* The tags fit the padding: rewrite the start of the file. */
        ok = FLAC__metadata_chain_write_with_callbacks(chain, true, f, io);
    } else {
        /* They outgrew it: write a new file and replace the old one. */
        size_t n = strlen(path);
        if (!(tmp_path = malloc(n + 5))) {
            st = madrip_fail_memory(err);
            goto out;
        }
        memcpy(tmp_path, path, n);
        memcpy(tmp_path + n, ".tmp", 5);
        if (!(tmp = madrip_fopen(tmp_path, "w+b"))) {
            st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_CREATE,
                                  N_("%s: cannot create"), tmp_path);
            goto out;
        }
        ok = FLAC__metadata_chain_write_with_callbacks_and_tempfile(
            chain, true, f, io, tmp, io);
    }
    if (!ok) {
        st = madrip_fail(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                         N_("%s: cannot write"), path);
        goto out;
    }

out:
    if (f && fclose(f) != 0 && st == MADRIP_OK)
        st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                              N_("%s: cannot write"), path);
    if (tmp) {
        if (fclose(tmp) != 0 && st == MADRIP_OK)
            st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                                  N_("%s: cannot write"), tmp_path);
        if (st == MADRIP_OK && madrip_rename(tmp_path, path) != 0)
            st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_REPLACE,
                                  N_("%s: cannot replace it"), path);
        if (st != MADRIP_OK)
            madrip_remove(tmp_path);
    }
    free(tmp_path);
    if (it)
        FLAC__metadata_iterator_delete(it);
    if (chain)
        FLAC__metadata_chain_delete(chain);
    return st;
}

const madrip_encoder madrip_encoder_flac = {
    .info = {MADRIP_INFO_FLAC, .available = true},
    .settings_size = sizeof(flac_settings),
    .init = flac_init,
    .set_option = flac_set_option,
    .stream_size = sizeof(flac_stream),
    .open = flac_open,
    .write = flac_write,
    .finish = flac_finish,
    .close = flac_close,
    .update_tags = flac_update_tags,
};
