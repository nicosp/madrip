/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/**
 * @file analysis.h
 * What is worked out from the audio as it is read: ReplayGain and the
 * checksums that AccurateRip and rip logs use.  Each is a madrip_pcm_sink,
 * fed alongside the writer through a madrip_tee.
 */

#ifndef MADRIP_ANALYSIS_H
#define MADRIP_ANALYSIS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <madrip/madrip.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* ReplayGain                                                          */
/* ------------------------------------------------------------------ */

/**
 * ReplayGain 2.0: EBU R 128 integrated loudness (ITU-R BS.1770, measured
 * with libebur128), against a reference of -18 LUFS.  An album's gain
 * comes from the gated loudness of all its tracks together, not from
 * averaging theirs.
 */
typedef struct madrip_replaygain madrip_replaygain;

typedef struct madrip_gain {
    bool valid;        /**< False for silence, which has no loudness. */
    double loudness;   /**< Integrated loudness, LUFS. */
    double gain;       /**< dB to reach -18 LUFS. */
    double peak;       /**< Highest sample, 1.0 being full scale. */
    double true_peak;  /**< Highest inter-sample peak (4x oversampled). */
} madrip_gain;

MADRIP_API madrip_status madrip_replaygain_new(madrip_replaygain **rg,
                                               madrip_error *err);
MADRIP_API void madrip_replaygain_free(madrip_replaygain *rg);

/** Start measuring a track; its audio goes to madrip_replaygain_sink(). */
MADRIP_API madrip_status madrip_replaygain_start_track(madrip_replaygain *rg,
                                                       madrip_error *err);
MADRIP_API int madrip_replaygain_sink(void *rg, const int16_t *samples,
                                      size_t frames);
/** The track's gain.  It then counts towards the album's. */
MADRIP_API madrip_status madrip_replaygain_end_track(madrip_replaygain *rg,
                                                     madrip_gain *track,
                                                     madrip_error *err);
/** The gain of every track ended so far, together. */
MADRIP_API madrip_status madrip_replaygain_album(madrip_replaygain *rg,
                                                 madrip_gain *album,
                                                 madrip_error *err);

/**
 * Set REPLAYGAIN_TRACK_GAIN and _PEAK (or the ALBUM ones) in @p tags,
 * "-6.52 dB" and "0.988525", the peak being the true peak if
 * @p true_peak.  Removes them for an invalid gain.
 */
MADRIP_API bool madrip_gain_to_tags(const madrip_gain *gain, bool album,
                                    bool true_peak, madrip_tags *tags);

/* ------------------------------------------------------------------ */
/* Checksums                                                           */
/* ------------------------------------------------------------------ */

/**
 * A track's AccurateRip v1 and v2 checksums, and the CRC32 of its audio.
 *
 * AccurateRip leaves out the first five sectors of a disc's first track
 * (all but the last frame of them) and the last five of its last track,
 * which drives cannot all read; say which track this is.  The checksums
 * match the database only for audio read with the drive's offset
 * corrected.
 */
typedef struct madrip_checksum {
    /* Internal state: use the functions. */
    uint64_t frame;      /* frames seen, counting from 1 */
    uint64_t check_from, check_to;
    uint32_t v1, v2_high, crc;
    uint32_t any;        /* every sample ORed: 0 while all are */
} madrip_checksum;

typedef struct madrip_checksums {
    uint32_t accuraterip_v1;
    uint32_t accuraterip_v2;
    uint32_t crc32;      /**< Of every sample, as EAC's copy CRC. */
    /** Every sample is 0: the track is digital silence.  (Unlike
     * AccurateRip's checksums of 0, this counts the first and last
     * track's edges, which they leave out.) */
    bool silent;
} madrip_checksums;

/**
 * Start a track of @p frames stereo frames.  @p first and @p last say
 * whether it is the disc's first or last audio track (both for a
 * one-track disc).
 */
MADRIP_API void madrip_checksum_init(madrip_checksum *c, uint64_t frames,
                                     bool first, bool last);
MADRIP_API int madrip_checksum_sink(void *c, const int16_t *samples,
                                    size_t frames);
MADRIP_API void madrip_checksum_result(const madrip_checksum *c,
                                       madrip_checksums *out);

/* ------------------------------------------------------------------ */
/* De-emphasis                                                         */
/* ------------------------------------------------------------------ */

/** Frames the de-emphasis filter passes on at once. */
#define MADRIP_DEEMPHASIS_CHUNK 4096

/**
 * CD de-emphasis: the inverse of the 50/15 us pre-emphasis some discs
 * were mastered with (the TOC's and the Q sub-channel's flag), as a
 * biquad within 0.01 dB of it from 20 Hz to 20 kHz.  A madrip_pcm_sink
 * that passes the filtered samples, rounded and kept within 16 bits, to
 * @c next.  Start one for each track: a filter's state is its track's.
 */
typedef struct madrip_deemphasis {
    /* Internal state: use the functions. */
    double x[2][2], y[2][2]; /* each channel's last two inputs and outputs */
    madrip_pcm_sink next;
    void *opaque;
    int16_t out[MADRIP_DEEMPHASIS_CHUNK * MADRIP_CHANNELS];
} madrip_deemphasis;

MADRIP_API void madrip_deemphasis_init(madrip_deemphasis *d,
                                       madrip_pcm_sink next, void *opaque);
MADRIP_API int madrip_deemphasis_sink(void *d, const int16_t *samples,
                                      size_t frames);

#ifdef __cplusplus
}
#endif

#endif
