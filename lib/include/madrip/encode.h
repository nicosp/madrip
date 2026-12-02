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
    const char *name;        /**< "flac" */
    const char *description; /**< "FLAC (Free Lossless Audio Codec)" */
    const char *extension;   /**< "flac", without the dot */
    bool lossless;           /**< It keeps the audio exactly. */
    bool tags;               /**< The format stores tags. */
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

/** Every encoder libmadrip knows, built in or not (see available), in
 * order: @p index from 0 until NULL. */
MADRIP_API const madrip_encoder_info *madrip_encoder_get(size_t index);
/** The encoder named @p name, built in or not, or NULL. */
MADRIP_API const madrip_encoder_info *madrip_encoder_find(const char *name);

/** An output format, an encoder with its options and picture, which
 * writes files: madrip_writer_open(). */
typedef struct madrip_output madrip_output;

/** A new output, with its defaults, for the encoder named @p encoder;
 * MADRIP_ERR_UNSUPPORTED if this build left it out. */
MADRIP_API madrip_status madrip_output_new(const char *encoder,
                                           madrip_output **output,
                                           madrip_error *err);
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

/** A picture to embed: the front cover. */
typedef struct madrip_picture {
    const unsigned char *data; /**< the image file's bytes */
    size_t size;       /**< bytes at data */
    const char *mime;  /**< "image/jpeg" or "image/png" */
    /** width in pixels, 0 if not known */
    int width, height; /**< height in pixels, 0 if not known */
    int depth;         /**< bits per pixel, 0 if not known */
} madrip_picture;

/** Whether @p size bytes of @p data are a JPEG or PNG image: if so,
 * @p picture says so, its dimensions included, and points to @p data. */
MADRIP_API bool madrip_picture_probe(const unsigned char *data, size_t size,
                                     madrip_picture *picture);

/**
 * Embed @p picture, as the front cover, in each file this output writes
 * from now on, and keep it when their tags are rewritten: FLAC (a
 * PICTURE block), Opus (METADATA_BLOCK_PICTURE), MP3 (APIC); WAV and PCM
 * have none.  It is copied.  NULL embeds none.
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
 * @param writer set to the writer, for madrip_writer_finish() or
 *   madrip_writer_abort(); NULL on failure.
 * @param count how many outputs and paths.
 * @param outputs the outputs, which must outlive the writer.
 * @param paths the files to write.
 * @param err where an error is reported, or NULL.
 */
MADRIP_API madrip_status madrip_writer_open(madrip_writer **writer,
                                            size_t count,
                                            madrip_output *const *outputs,
                                            const char *const *paths,
                                            const madrip_tags *tags,
                                            uint64_t frames,
                                            madrip_error *err);

/** A madrip_pcm_sink: pass it with the writer as its opaque pointer. */
MADRIP_API int madrip_writer_sink(void *writer, const int16_t *samples,
                                  size_t frames);

/** Why the sink failed, after it returned non-zero. */
MADRIP_API madrip_status madrip_writer_error(const madrip_writer *writer,
                                             madrip_error *err);

/** Finish and close every file, and free the writer. */
MADRIP_API madrip_status madrip_writer_finish(madrip_writer *writer,
                                              madrip_error *err);

/** Stop, delete the files written, and free the writer. */
MADRIP_API void madrip_writer_abort(madrip_writer *writer);

/* ------------------------------------------------------------------ */
/* Sending the audio to several sinks                                  */
/* ------------------------------------------------------------------ */

/** The most sinks a tee holds. */
#define MADRIP_TEE_MAX 8

/** Several sinks fed the same audio, in order.  The first to fail stops
 * the read. */
typedef struct madrip_tee {
    size_t count; /**< Sinks added. */
    /** The sinks, in order, each with its opaque pointer. */
    struct {
        madrip_pcm_sink sink;
        void *opaque;
    } sinks[MADRIP_TEE_MAX];
} madrip_tee;

/** An empty tee, to add sinks to (as one zeroed, `= {0}`, is). */
MADRIP_API void madrip_tee_init(madrip_tee *tee);
/** Add a sink; false when the tee is full. */
MADRIP_API bool madrip_tee_add(madrip_tee *tee, madrip_pcm_sink sink,
                               void *opaque);
/** A madrip_pcm_sink: pass it with the tee as its opaque pointer. */
MADRIP_API int madrip_tee_sink(void *tee, const int16_t *samples,
                               size_t frames);

#ifdef __cplusplus
}
#endif

#endif
