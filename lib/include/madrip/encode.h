/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/**
 * @file encode.h
 * Writing tracks to files, in one or several formats at once.
 *
 * - An *encoder* is a format libmadrip can write: "flac", "wav", "pcm".
 * - An *output* is an encoder with its settings (FLAC at level 8, say).
 *   Make one per format wanted, once, and use it for every track.
 * - A *writer* writes one track to every output given at once: it is a
 *   madrip_pcm_sink, so it goes straight into madrip_read_track(), and
 *   every encoder gets the same samples.
 *
 * Some tags are only known once the whole track or album has been read
 * (ReplayGain, AccurateRip results), so a finished file's tags can be
 * rewritten with madrip_output_update_tags().
 */

#ifndef MADRIP_ENCODE_H
#define MADRIP_ENCODE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <madrip/core.h>
#include <madrip/tags.h>

#ifdef __cplusplus
extern "C" {
#endif

/** An encoder: a format madrip writes. */
typedef struct madrip_encoder_info {
    /** The library's sizeof: a field newer than the libmadrip running is
     * there only if MADRIP_HAS_FIELD() says so. */
    size_t size;
    const char *name;        /**< "flac" */
    const char *description; /**< "FLAC (Free Lossless Audio Codec)" */
    const char *extension;   /**< "flac", without the dot */
    bool lossless;           /**< It keeps the audio exactly. */
    /** The format can store tags: WAV only if its "tags" option is set,
     * which is not the default. */
    bool tags;
    /** The options madrip_output_set_option() takes, one per line, as
     * "name=default: description"; what an option takes may follow its
     * default in brackets: "name=8 (0 to 8): ..." a whole number in that
     * range, "name=vbr (vbr|cbr): ..." one of the words. */
    const char *options;
    /** False if this build of libmadrip left the format out (it needs a
     * library it was built without): madrip_output_new() then fails with
     * MADRIP_ERR_UNSUPPORTED. */
    bool available;
    /** The library it needs, "libFLAC", or NULL for none. */
    const char *library;
} madrip_encoder_info;

/** @p ctx's encoders (codec.h), in order: @p index from 0 until NULL.
 * A NULL @p ctx gives libmadrip's own, built in or not (see available),
 * for as long as it is loaded.  A context's is valid until an encoder is
 * added to it or taken out, or it is freed: ask again rather than keep
 * it. */
MADRIP_API const madrip_encoder_info *madrip_encoder_get(const madrip_ctx *ctx,
                                                         size_t index);
/** @p ctx's encoder named @p name, or NULL; a NULL @p ctx looks among
 * libmadrip's own.  Valid as madrip_encoder_get()'s. */
MADRIP_API const madrip_encoder_info *madrip_encoder_find(const madrip_ctx *ctx,
                                                          const char *name);

/** An output format, an encoder with its options and picture, which
 * writes files: madrip_writer_open(). */
typedef struct madrip_output madrip_output;

/**
 * A new output, with its defaults, for @p ctx's encoder named @p encoder
 * (libmadrip's own for a NULL @p ctx); MADRIP_ERR_UNSUPPORTED if this
 * build left it out.
 * @return the output, which madrip_output_free() frees, or NULL: why in
 *   @p err.
 */
MADRIP_API madrip_output *
madrip_output_new(madrip_ctx *ctx, const char *encoder, madrip_error *err);
/** Free @p output; NULL does nothing. */
MADRIP_API void madrip_output_free(madrip_output *output);
/** The output's encoder, or NULL for a NULL @p output. */
MADRIP_API const madrip_encoder_info *
madrip_output_encoder(const madrip_output *output);

/** Set an encoder option, such as FLAC's "compression-level" to "8". */
MADRIP_API madrip_status madrip_output_set_option(madrip_output *output,
                                                  const char *name,
                                                  const char *value,
                                                  madrip_error *err);

/**
 * Replace the tags of a file this output wrote.  A no-op for formats
 * without tags.  Formats with tags leave room for this, so it rewrites
 * only the start of the file unless the tags outgrow that room.
 */
MADRIP_API madrip_status madrip_output_update_tags(const madrip_output *output,
                                                   const char *path,
                                                   const madrip_tags *tags,
                                                   madrip_error *err);

/** A picture to embed: the front cover.  Frozen: what more embedding it
 * takes (a picture type, a description) will be a function's. */
typedef struct madrip_picture {
    const unsigned char *data; /**< the image file's bytes */
    size_t size;       /**< bytes at data */
    const char *mime;  /**< "image/jpeg" or "image/png" */
    int width;         /**< in pixels, 0 if not known */
    int height;        /**< in pixels, 0 if not known */
    int depth;         /**< bits per pixel, 0 if not known */
} madrip_picture;

/** Whether @p size bytes of @p data are a JPEG or PNG image: if so,
 * @p picture says so, its dimensions included, and points to @p data. */
MADRIP_API bool madrip_picture_probe(const unsigned char *data, size_t size,
                                     madrip_picture *picture);

/**
 * Embed @p picture, as the front cover, in each file this output writes
 * from now on, and keep it when their tags are rewritten: FLAC (a
 * PICTURE block), Opus (METADATA_BLOCK_PICTURE), MP3 and WAV with
 * tags=true (APIC), ALAC (covr), WavPack (its APEv2 tag's Cover Art
 * (Front)); PCM has none.  It is copied.  NULL
 * embeds none.
 */
MADRIP_API madrip_status madrip_output_set_picture(
    madrip_output *output, const madrip_picture *picture, madrip_error *err);

/** Files of one track being written, one for each output. */
typedef struct madrip_writer madrip_writer;

/**
 * Start writing a track to @p count outputs, @p outputs[i] to @p paths[i]
 * (UTF-8; "-" for standard output, for at most one of them).
 *
 * @param tags the track's tags, or NULL.
 * @param frames the track's length in stereo frames, if known (0 if not),
 *   which some formats record up front.
 * @param count how many outputs and paths.
 * @param outputs the outputs, which must outlive the writer.
 * @param paths the files to write.
 * @param err where an error is reported, or NULL.
 * @return the writer, for madrip_writer_finish() or madrip_writer_abort(),
 *   or NULL: why in @p err.
 */
MADRIP_API madrip_writer *
madrip_writer_open(size_t count, madrip_output *const *outputs,
                   const char *const *paths, const madrip_tags *tags,
                   uint64_t frames, madrip_error *err);

/**
 * What to poll to give @p writer's track up, with @p cancel_data; NULL, the
 * default, for never.  An encoder that takes long to finish asks
 * (madrip_file_cancelled()), as libmadrip-app's commands do: feeding or
 * finishing then fails with MADRIP_ERR_CANCELLED, on the thread that calls
 * them, and finishing leaves none of the track's files.
 * @since 0.2
 */
MADRIP_AVAILABLE_IN_0_2 void madrip_writer_set_cancel(madrip_writer *writer,
                                                      madrip_cancel_cb cancel,
                                                      void *cancel_data);

/** Encode @p frames more into every file. */
MADRIP_API madrip_status madrip_writer_feed(madrip_writer *writer,
                                            const int16_t *samples,
                                            size_t frames, madrip_error *err);
/** madrip_writer_feed() as a madrip_pcm_sink, for a reader's or another
 * sink's callback: its callback data is the madrip_writer. */
MADRIP_API madrip_status madrip_writer_sink(void *callback_data,
                                            const int16_t *samples,
                                            size_t frames, madrip_error *err);

/** Finish and close every file, and free the writer. */
MADRIP_API madrip_status madrip_writer_finish(madrip_writer *writer,
                                              madrip_error *err);

/** Stop, delete the files written, and free the writer. */
MADRIP_API void madrip_writer_abort(madrip_writer *writer);

#ifdef __cplusplus
}
#endif

#endif
