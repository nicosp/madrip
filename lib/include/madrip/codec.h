/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/**
 * @file codec.h
 * A program's own formats: encoders that write them, decoders that read
 * them back.
 *
 * Each context has the formats libmadrip has built in: encoders for
 * flac, opus, mp3, alac, wavpack, wav, aiff and pcm, decoders for wav,
 * aiff, flac, alac and wavpack.  A program may add its own, replace a
 * built-in one with its own of the same name, or remove one, before the
 * context is used: every session, output and verification made with the
 * context then has the formats as they are.
 *
 * - An *encoder* (madrip_encoder_class) writes one track to a file
 *   libmadrip has opened for it (madrip_file).  Its name is the one rips
 *   take in their formats and options (madrip_rip_options.formats).
 * - A *decoder* (madrip_decoder_class) reads a file back for
 *   madrip_verify_files() and madrip_repair_files(), and for a rip that
 *   resumes: it says whether a file is of its format from its first
 *   bytes, how long it is, and gives its samples.  Only a lossless one
 *   (madrip_decoder_info.lossless) is read: a lossy file's audio is not
 *   the disc's, and cannot be verified.
 *
 * A file written by an encoder of a program's own can be read back by a
 * decoder of the same name; madrip_repair_files() writes a repaired file
 * of such a format with the context's encoder of the decoder's name.
 *
 * The classes and what they point to must outlive the context, and every
 * output made with it: a static const struct, as libmadrip's own are.
 * Their callbacks may be called from any thread that uses the context,
 * one stream at a time each.
 */

#ifndef MADRIP_CODEC_H
#define MADRIP_CODEC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <madrip/core.h>
#include <madrip/tags.h>
#include <madrip/encode.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Its format checked as printf's (MinGW's GCC: as C99's, not
 * Microsoft's). */
/** @cond */
#if defined(__MINGW32__) && !defined(__clang__)
#define MADRIP_CODEC_PRINTF_ __attribute__((format(gnu_printf, 4, 5)))
#elif defined(__GNUC__)
#define MADRIP_CODEC_PRINTF_ __attribute__((format(printf, 4, 5)))
#else
#define MADRIP_CODEC_PRINTF_
#endif
/** @endcond */

/**
 * Record an error in @p err (which may be NULL) for libmadrip, from an
 * encoder's or decoder's callback: @p status, @p code (MADRIP_CODE_NONE,
 * or one of libmadrip's that fits) and the message, which libmadrip shows
 * as it is, so it should be in the process's language.
 * @return @p status, for "return madrip_error_set(...)".
 */
MADRIP_API madrip_status madrip_error_set(madrip_error *err,
                                          madrip_status status,
                                          madrip_code code, const char *fmt,
                                          ...) MADRIP_CODEC_PRINTF_;
#undef MADRIP_CODEC_PRINTF_

/** A file libmadrip has opened for an encoder: a track's, or standard
 * output, which cannot seek or be read. */
typedef struct madrip_file madrip_file;

/** Write @p size bytes at @p data, all of them, where the file is. */
MADRIP_API madrip_status madrip_file_write(madrip_file *file,
                                           const unsigned char *data,
                                           size_t size, madrip_error *err);
/** Read up to @p size bytes into @p data, where the file is: how many in
 * @p got, 0 at its end. */
MADRIP_API madrip_status madrip_file_read(madrip_file *file,
                                          unsigned char *data, size_t size,
                                          size_t *got, madrip_error *err);
/** Go to @p offset bytes from the file's start: MADRIP_ERR_UNSUPPORTED on
 * standard output. */
MADRIP_API madrip_status madrip_file_seek(madrip_file *file, int64_t offset,
                                          madrip_error *err);
/** Where the file is, in bytes from its start; -1 if not known. */
MADRIP_API int64_t madrip_file_tell(madrip_file *file);
/** Whether the file can seek and be read: not standard output. */
MADRIP_API bool madrip_file_can_seek(const madrip_file *file);
/** The file's path, as it was given ("-" for standard output). */
MADRIP_API const char *madrip_file_path(const madrip_file *file);
/**
 * The writer that writes @p file: the same for each format's file that one
 * madrip_writer_open() opened, NULL for a file no writer opened.  The
 * streams of one writer are given the same samples, in the same calls and
 * order, every one of them before any is finished: an encoder may share
 * work among them, as libmadrip-app's commands share the WAV file they
 * read.  It is the writer only while it is open.
 * @since 0.2
 */
MADRIP_AVAILABLE_IN_0_2 const madrip_writer *
madrip_file_writer(const madrip_file *file);
/**
 * Whether the track @p file is of is to be given up
 * (madrip_writer_set_cancel(); a rip's cancel callback, or
 * madrip_rip_cancel()): for an encoder to ask as it works, from write or
 * finish alone, if they may take more than a moment, and then return
 * MADRIP_ERR_CANCELLED.
 * @since 0.2
 */
MADRIP_AVAILABLE_IN_0_2 bool madrip_file_cancelled(const madrip_file *file);

/**
 * An encoder of a program's own, for madrip_ctx_add_encoder().  Make it
 * with madrip_encoder_class_init(), then fill it in; later versions add
 * fields only at its end.
 *
 * An output (madrip_output_new()) has the encoder's settings:
 * settings_size bytes, zeroed, which init sets to its defaults and
 * set_option changes.  Each track written is a stream: stream_size
 * bytes, zeroed, from open to close.  Samples are 16-bit stereo at
 * 44100 Hz, interleaved, in host byte order.
 */
typedef struct madrip_encoder_class {
    /** Its size as the caller's header has it, which
     * madrip_encoder_class_init() sets. */
    size_t size;
    /** What madrip_encoder_find() gives for it: its name (unique in the
     * context; one of libmadrip's replaces that one), its file name
     * extension, whether it is lossless, its options.  available is
     * taken to be true. */
    const madrip_encoder_info *info;
    /** Passed to init, for an encoder that serves several classes. */
    void *data;

    size_t settings_size; /**< bytes of an output's settings; may be 0 */
    /** Set @p settings to the defaults.  May be NULL. */
    void (*init)(void *settings, void *data);
    /** Set an option (madrip_output_set_option()): an error naming the
     * option and value if it is not one.  NULL for an encoder without
     * options. */
    madrip_status (*set_option)(void *settings, const char *name,
                                const char *value, madrip_error *err);

    size_t stream_size; /**< bytes of a stream's state; may be 0 */
    /**
     * Start a track in @p file: @p tags (NULL for none), @p picture (the
     * front cover, or NULL), its length in frames if known (else 0).
     * Required.
     */
    madrip_status (*open)(void *stream, const void *settings, madrip_file *file,
                          const madrip_tags *tags,
                          const madrip_picture *picture, uint64_t frames,
                          madrip_error *err);
    /** Encode @p frames frames of @p samples.  Required. */
    madrip_status (*write)(void *stream, const int16_t *samples, size_t frames,
                           madrip_error *err);
    /** Write what is left, and complete the file's headers.  Required. */
    madrip_status (*finish)(void *stream, madrip_error *err);
    /** Release the stream, finished or not; libmadrip closes the file.
     * May be NULL. */
    void (*close)(void *stream);

    /** Rewrite the tags of a finished file at @p path
     * (madrip_output_update_tags()).  NULL for a format without tags. */
    madrip_status (*update_tags)(const void *settings, const char *path,
                                 const madrip_tags *tags,
                                 const madrip_picture *picture,
                                 madrip_error *err);
} madrip_encoder_class;

/** Fill the first @p size bytes of @p cls with none, and its size with
 * @p size: what madrip_encoder_class_init() calls. */
MADRIP_API void madrip_encoder_class_init_sized(madrip_encoder_class *cls,
                                                size_t size);
/** Make @p cls empty, with this header's size. */
#define madrip_encoder_class_init(cls)                                         \
    madrip_encoder_class_init_sized((cls), sizeof(madrip_encoder_class))

/**
 * Add @p cls to @p ctx's encoders, last; or, if it has the name of one
 * of them, in its place (a built-in one too).  Outputs made before keep
 * the encoder they were made with.
 */
MADRIP_API madrip_status madrip_ctx_add_encoder(madrip_ctx *ctx,
                                                const madrip_encoder_class *cls,
                                                madrip_error *err);
/** Take the encoder named @p name out of @p ctx's: a rip asking for it
 * then fails as for a format there is not.  MADRIP_ERR_NOT_FOUND if
 * there is none. */
MADRIP_API madrip_status madrip_ctx_remove_encoder(madrip_ctx *ctx,
                                                   const char *name,
                                                   madrip_error *err);

/** A decoder: a format madrip reads back.  Frozen, as libmadrip has it
 * of a decoder class. */
typedef struct madrip_decoder_info {
    /** The library's sizeof: a field newer than the libmadrip running is
     * there only if MADRIP_HAS_FIELD() says so. */
    size_t size;
    const char *name;        /**< "flac": an encoder's of the same name */
    const char *description; /**< "FLAC (Free Lossless Audio Codec)" */
    /** It gives the audio exactly as it was encoded, so that its files can
     * be verified and repaired.  A lossy format's decoder (false) is
     * recognised, so that its files are refused as lossy
     * (MADRIP_E_FILE_NOT_LOSSLESS), and never read. */
    bool lossless;
    /** False if this build of libmadrip left it out: its files are
     * recognised, and reading them fails with MADRIP_ERR_UNSUPPORTED. */
    bool available;
    /** The library it needs, "libFLAC", or NULL for none. */
    const char *library;
} madrip_decoder_info;

/** The longest start of a file a decoder is shown, to recognise it. */
#define MADRIP_DECODER_HEAD 16

/**
 * A decoder of a program's own, for madrip_ctx_add_decoder().  Make it
 * with madrip_decoder_class_init(), then fill it in; later versions add
 * fields only at its end.  Its callbacks are given its data.
 */
typedef struct madrip_decoder_class {
    /** Its size as the caller's header has it, which
     * madrip_decoder_class_init() sets. */
    size_t size;
    /** Its name (unique in the context; one of libmadrip's replaces
     * that one), description, and whether it is lossless.  available is
     * taken to be true. */
    const madrip_decoder_info *info;
    void *data; /**< passed to each callback */

    /** Whether a file is of this format, from its first @p len bytes
     * (MADRIP_DECODER_HEAD, fewer if it is shorter).  The context's
     * decoders are asked in order, and the first that says so reads it.
     * Required. */
    bool (*recognise)(void *data, const unsigned char *head, size_t len);
    /** The file's length, in frames: an error for one that is not 16-bit
     * stereo audio at 44100 Hz (MADRIP_E_FILE_NOT_CD_AUDIO), not lossless
     * though its format can be (MADRIP_E_FILE_NOT_LOSSLESS: a hybrid
     * file without its correction), or that cannot be read.  Required
     * for a lossless decoder; a lossy one's is never called. */
    madrip_status (*probe)(void *data, const char *path, uint64_t *frames,
                           madrip_error *err);
    /** Every sample of the file, in order, to @p sink: what probe says,
     * neither more nor less, or an error.  A sink's error is returned as
     * it is.  Required for a lossless decoder. */
    madrip_status (*read)(void *data, const char *path, madrip_pcm_sink sink,
                          void *sink_data, madrip_error *err);
    /** The file's tags, set in @p tags (madrip_tags_set()), which a
     * repaired file keeps.  NULL for a format without them. */
    madrip_status (*read_tags)(void *data, const char *path, madrip_tags *tags,
                               madrip_error *err);
} madrip_decoder_class;

/** Fill the first @p size bytes of @p cls with none, and its size with
 * @p size: what madrip_decoder_class_init() calls. */
MADRIP_API void madrip_decoder_class_init_sized(madrip_decoder_class *cls,
                                                size_t size);
/** Make @p cls empty, with this header's size. */
#define madrip_decoder_class_init(cls)                                         \
    madrip_decoder_class_init_sized((cls), sizeof(madrip_decoder_class))

/** Add @p cls to @p ctx's decoders, last; or, if it has the name of one
 * of them, in its place (a built-in one too). */
MADRIP_API madrip_status madrip_ctx_add_decoder(madrip_ctx *ctx,
                                                const madrip_decoder_class *cls,
                                                madrip_error *err);
/** Take the decoder named @p name out of @p ctx's: its files are then not
 * read, as files of a format madrip does not know.  MADRIP_ERR_NOT_FOUND
 * if there is none. */
MADRIP_API madrip_status madrip_ctx_remove_decoder(madrip_ctx *ctx,
                                                   const char *name,
                                                   madrip_error *err);

/** @p ctx's decoders, in the order they are asked: @p index from 0 until
 * NULL.  A NULL @p ctx gives libmadrip's own.  A context's is valid until a
 * decoder is added to it or taken out, or it is freed. */
MADRIP_API const madrip_decoder_info *madrip_decoder_get(const madrip_ctx *ctx,
                                                         size_t index);
/** @p ctx's decoder named @p name, or NULL; a NULL @p ctx looks among
 * libmadrip's own.  Valid as madrip_decoder_get()'s. */
MADRIP_API const madrip_decoder_info *madrip_decoder_find(const madrip_ctx *ctx,
                                                          const char *name);

#ifdef __cplusplus
}
#endif

#endif
