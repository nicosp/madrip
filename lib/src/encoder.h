/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The interface every built-in encoder implements.  Adding a format:
 *   - enc_NAME.c, defining madrip_encoder_NAME, and its MADRIP_INFO_NAME
 *     below;
 *   - codecs.c: listed in builtin_encoders (and, if the library it needs
 *     can be left out, a NAME_missing for when it is); a decoder too, in
 *     builtin_decoders, if verify and repair are to read it;
 *   - lib/meson.build: the source, its library and MADRIP_HAVE_NAME;
 *     components.c, that library's version;
 *   - its errors' codes, at the end of codes.txt.
 * The command line, the window and the settings find it by itself:
 * none of them names a format.  A program adds one of its own without
 * any of this, through codec.h's madrip_encoder_class.
 */

#ifndef MADRIP_ENCODER_H
#define MADRIP_ENCODER_H

#include <stdio.h>

#include "compat.h"
#include "internal.h"
#include <madrip/core.h>
#include <madrip/tags.h>
#include <madrip/encode.h>

typedef struct madrip_encoder {
    madrip_encoder_info info;

    /* An output's settings: settings_size bytes, set to the defaults by
     * init, changed by set_option. */
    size_t settings_size;
    void (*init)(void *settings);
    madrip_status (*set_option)(void *settings, const char *name,
                                const char *value, madrip_error *err);

    /* A stream: one track being written, stream_size bytes, zeroed.  The
     * writer opens and closes the file; the encoder only writes to it
     * (and may seek, which fails on standard output).  Samples are in
     * host byte order. */
    size_t stream_size;
    /* @picture is the front cover to embed, or NULL. */
    madrip_status (*open)(void *stream, const void *settings, FILE *file,
                          const madrip_tags *tags,
                          const madrip_picture *picture, uint64_t frames,
                          madrip_error *err);
    madrip_status (*write)(void *stream, const int16_t *samples, size_t frames,
                           madrip_error *err);
    /* Flush what is left and complete the file's headers. */
    madrip_status (*finish)(void *stream, madrip_error *err);
    /* Release the stream, finished or not.  May be NULL. */
    void (*close)(void *stream);

    /* Replace a finished file's tags; NULL for formats without tags. */
    madrip_status (*update_tags)(const void *settings, const char *path,
                                 const madrip_tags *tags,
                                 const madrip_picture *picture,
                                 madrip_error *err);
} madrip_encoder;

/* Each format's info is defined once, here, whether it is built or not:
 * encode.c lists the ones left out by this alone.  available is set where
 * the encoder is defined. */
#define MADRIP_INFO_FLAC                                                       \
    .size = sizeof(madrip_encoder_info), .name = "flac",                       \
    .description = "FLAC (Free Lossless Audio Codec)", .extension = "flac",    \
    .lossless = true, .tags = true, .library = "libFLAC",                      \
    .options = "compression-level=8 (0 to 8): 0 the fastest, 8 the "           \
               "smallest\n"                                                    \
               "verify=true: decode what is written and compare\n"             \
               "padding=8192 (0 to 16777216): bytes left for tags added "      \
               "later\n"
#define MADRIP_INFO_MP3                                                        \
    .size = sizeof(madrip_encoder_info), .name = "mp3",                        \
    .description = "MP3, with LAME, tagged with ID3v2.4", .extension = "mp3",  \
    .lossless = false, .tags = true, .library = "LAME",                        \
    .options = "mode=vbr (vbr|cbr): VBR, a variable bitrate (vbr-quality), "   \
               "or CBR, a constant one (bitrate)\n"                            \
               "vbr-quality=2 (0 to 9): VBR's, 0 the best, 9 the "             \
               "smallest\n"                                                    \
               "bitrate=320 (32|40|48|56|64|80|96|112|128|160|192|224|"        \
               "256|320): CBR's bitrate in kbit/s\n"                           \
               "padding=4096 (0 to 1048576): bytes left in the ID3 tag "       \
               "for tags added later\n"
#define MADRIP_INFO_OPUS                                                       \
    .size = sizeof(madrip_encoder_info), .name = "opus",                       \
    .description = "Opus, in Ogg, with libopusenc", .extension = "opus",       \
    .lossless = false, .tags = true, .library = "libopusenc",                  \
    .options = "bitrate=160 (6 to 510): in kbit/s\n"                           \
               "complexity=10 (0 to 10): 0 the fastest, 10 the best\n"         \
               "vbr=true: a variable bitrate, else constant\n"                 \
               "padding=4096 (0 to 1048576): bytes left in the comment "       \
               "header for tags added later\n"

#define MADRIP_INFO_ALAC                                                       \
    .size = sizeof(madrip_encoder_info), .name = "alac",                       \
    .description = "ALAC (Apple Lossless), in .m4a", .extension = "m4a",       \
    .lossless = true, .tags = true, .options = ""
#define MADRIP_INFO_WAV                                                        \
    .size = sizeof(madrip_encoder_info), .name = "wav",                        \
    .description = "WAV: PCM with a RIFF header", .extension = "wav",          \
    .lossless = true, .tags = true,                                            \
    .options = "tags=false: tags after the samples, an ID3v2 chunk and a "     \
               "RIFF INFO list, which few players read\n"
#define MADRIP_INFO_WAVPACK                                                    \
    .size = sizeof(madrip_encoder_info), .name = "wavpack",                    \
    .description = "WavPack, lossless", .extension = "wv", .lossless = true,   \
    .tags = true, .library = "WavPack",                                        \
    .options = "level=2 (0 to 3): 0 fast, 1 normal, 2 high, 3 very high\n"     \
               "extra=0 (0 to 6): more searching, a little smaller, "          \
               "slower to encode\n"                                            \
               "md5=true: the audio's MD5 stored, as wavpack -m stores it, "   \
               "which madrip verify and wvunpack -m check\n"
#define MADRIP_INFO_AIFF                                                       \
    .size = sizeof(madrip_encoder_info), .name = "aiff",                       \
    .description = "AIFF: PCM, big-endian, tagged with ID3v2",                 \
    .extension = "aiff", .lossless = true, .tags = true, .options = ""
#define MADRIP_INFO_PCM                                                        \
    .size = sizeof(madrip_encoder_info), .name = "pcm",                        \
    .description = "Raw PCM: 16-bit signed little-endian stereo at "           \
                   "44.1 kHz, exactly as read",                                \
    .extension = "pcm", .lossless = true, .tags = false, .options = ""

extern const madrip_encoder madrip_encoder_pcm;
extern const madrip_encoder madrip_encoder_wav;
extern const madrip_encoder madrip_encoder_aiff;
#ifdef MADRIP_HAVE_FLAC
extern const madrip_encoder madrip_encoder_flac;
#endif
#ifdef MADRIP_HAVE_WAVPACK
extern const madrip_encoder madrip_encoder_wavpack;
#endif
#ifdef MADRIP_HAVE_MP3
extern const madrip_encoder madrip_encoder_mp3;
#endif
#ifdef MADRIP_HAVE_OPUS
extern const madrip_encoder madrip_encoder_opus;
#endif
extern const madrip_encoder madrip_encoder_alac;

#endif
