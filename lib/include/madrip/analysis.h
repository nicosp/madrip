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

#include <madrip/core.h>
#include <madrip/tags.h>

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

/** A track's or an album's ReplayGain. */
typedef struct madrip_gain {
    bool valid;        /**< False for silence, which has no loudness. */
    double loudness;   /**< Integrated loudness, LUFS. */
    double gain;       /**< dB to reach -18 LUFS. */
    double peak;       /**< Highest sample, 1.0 being full scale. */
    double true_peak;  /**< Highest inter-sample peak (4x oversampled). */
} madrip_gain;

/**
 * A new measurement, of no tracks yet.
 * @return the measurement, which madrip_replaygain_free() frees, or NULL:
 *   why in @p err.
 */
MADRIP_API madrip_replaygain *madrip_replaygain_new(madrip_error *err);
/** Free @p rg; NULL does nothing. */
MADRIP_API void madrip_replaygain_free(madrip_replaygain *rg);

/** Start measuring a track; its audio goes to madrip_replaygain_sink(). */
MADRIP_API madrip_status madrip_replaygain_start_track(madrip_replaygain *rg,
                                                       madrip_error *err);
/** A madrip_pcm_sink: pass it with the measurement as its opaque pointer.
 * It fails if no track was started. */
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
    uint64_t frame;      /**< frames seen, counting from 1 */
    /** first frame AccurateRip counts, from 1 */
    uint64_t check_from, check_to; /**< and the last */
    uint32_t v1;      /**< AccurateRip v1: the products' low halves summed */
    uint32_t v2_high; /**< their high halves summed: v2 is v1 plus this */
    uint32_t crc;     /**< CRC32 so far, before its final XOR */
    uint32_t any;        /**< every sample ORed: 0 while all are */
    uint64_t frames_total; /**< the track's length in frames */
    /** first frame CTDB's CRC covers, from 1 */
    uint64_t ctdb_from, ctdb_to; /**< and the last */
    uint32_t ctdb_crc;   /**< its CRC32 so far, before its final XOR */
    /** frames are left out of ctdb_crc; else ctdb_crc32 is crc32 */
    bool ctdb_trimmed;
} madrip_checksum;

/** A track's checksums: madrip_checksum_result(). */
typedef struct madrip_checksums {
    uint32_t accuraterip_v1; /**< AccurateRip v1 checksum. */
    uint32_t accuraterip_v2; /**< AccurateRip v2 checksum. */
    uint32_t crc32;      /**< Of every sample, as EAC's copy CRC. */
    /** Every sample is 0: the track is digital silence.  (Unlike
     * AccurateRip's checksums of 0, this counts the first and last
     * track's edges, which they leave out.) */
    bool silent;
    /** The CUETools database's track CRC: crc32 of the samples it covers,
     * those but the first audio track's first 10 sectors and the last
     * one's last 10 to 19 (madrip_checksum_set_ctdb()); crc32 itself for
     * the other tracks. */
    uint32_t ctdb_crc32;
} madrip_checksums;

/**
 * Start a track of @p frames stereo frames.  @p first and @p last say
 * whether it is the disc's first or last audio track (both for a
 * one-track disc).
 */
MADRIP_API void madrip_checksum_init(madrip_checksum *c, uint64_t frames,
                                     bool first, bool last);
/**
 * Leave the first @p skip_start and last @p skip_end frames of the track
 * out of the CTDB CRC (madrip_ctdb_track_window() gives them).  After
 * madrip_checksum_init(), before the first sample.
 */
MADRIP_API void madrip_checksum_set_ctdb(madrip_checksum *c,
                                         uint64_t skip_start,
                                         uint64_t skip_end);
/** A madrip_pcm_sink: pass it with the madrip_checksum as its opaque
 * pointer.  It never fails. */
MADRIP_API int madrip_checksum_sink(void *c, const int16_t *samples,
                                    size_t frames);
/** The track's checksums, once all its audio has been passed to
 * madrip_checksum_sink(). */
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
    /** each channel's last two inputs */
    double x[2][2], y[2][2]; /**< and its last two outputs */
    madrip_pcm_sink next;    /**< where the filtered samples go */
    void *opaque;            /**< next's opaque pointer */
    /** the filtered samples, passed to next */
    int16_t out[MADRIP_DEEMPHASIS_CHUNK * MADRIP_CHANNELS];
} madrip_deemphasis;

/** Start a filter, which passes its samples to @p next with @p opaque. */
MADRIP_API void madrip_deemphasis_init(madrip_deemphasis *d,
                                       madrip_pcm_sink next, void *opaque);
/** A madrip_pcm_sink: pass it with the filter as its opaque pointer.
 * It returns what @c next returns, when not 0. */
MADRIP_API int madrip_deemphasis_sink(void *d, const int16_t *samples,
                                      size_t frames);

#ifdef __cplusplus
}
#endif

#endif
