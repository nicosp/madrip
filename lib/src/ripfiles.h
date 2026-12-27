/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A rip from its files (ripfiles.c): madrip verify's and madrip repair's.
 */

#ifndef MADRIP_RIPFILES_H
#define MADRIP_RIPFILES_H

#include <stdbool.h>
#include <stdint.h>

#include <madrip/codec.h>
#include <madrip/core.h>
#include <madrip/verify.h>

enum file_kind {
    FILE_RAW_LE,
    FILE_RAW_BE,
    FILE_WAV,
    FILE_FLAC,
    FILE_ALAC,    /* in an M4A file (enc_alac.c) */
    FILE_WAVPACK, /* enc_wavpack.c */
    FILE_OTHER,   /* a program's decoder's (decoder) */
    FILE_SKIP
};

struct cue_file {
    char *path;            /* as a path to open */
    char type[32];         /* the cue sheet's: WAVE, BINARY... */
    enum file_kind kind;
    const madrip_decoder_class *decoder; /* FILE_OTHER's */
    uint64_t frames;       /* of audio, or sectors * 588 of data skipped */
    uint64_t data_offset;  /* WAV: where the samples begin */
    int32_t lead; /* PREGAPs' and POSTGAPs' silence before it, */
    int32_t inner; /* and within it (cue's gaps), in sectors */
    int32_t base;          /* where it begins on the timeline */
    int32_t last_index; /* the last INDEX 00 or 01 in it, in sectors */
    bool has_index, has_audio, has_data;
    int data_sector_bytes; /* its data tracks' */
};

struct cue_track {
    int number;
    bool audio;
    int sector_bytes;
    int mode;              /* a data track's: MODE1/... 1, MODE2/... 2 */
    int file0, file1;      /* INDEX 00's and 01's files; -1: none */
    /* Sectors into them, the silence within them before it counted. */
    int32_t index0, index1;
    int32_t silence; /* its PREGAP's, before its first INDEX */
    bool pregap_line; /* it has its PREGAP */
    bool ended; /* by a POSTGAP */
    int session;            /* REM SESSION's; 1 without one */
};

/* Silence that no file holds, a PREGAP's or a POSTGAP's, where a file has
 * the samples of both sides of it: before its sector @at. */
struct cue_gap {
    int file;
    int32_t at, length;
};

/* A data track that no file holds, as REM DATA TRACK has it: its place on
 * the disc, in sectors. */
struct cue_data {
    int number;
    int32_t start, length;
};

struct cue {
    struct cue_file files[MADRIP_MAX_TRACKS + 1];
    int file_count;
    struct cue_track tracks[MADRIP_MAX_TRACKS + 1];
    int track_count;
    struct cue_gap gaps[MADRIP_MAX_TRACKS + 1]; /* in the files' order */
    int gap_count;
    struct cue_data data[MADRIP_MAX_TRACKS]; /* in the sheet's order */
    int data_count;
    int32_t tail; /* silence after the last file: a POSTGAP */
    int32_t end;           /* of the timeline */
    int session;           /* the last REM SESSION's; 0: none yet */
    int disc; /* REM DISCNUMBER's; 0: none */
};

/* A rip's log, cue sheet, files and TOC. */
struct ripfiles {
    struct cue *cue;      /* its files placed on the timeline */
    madrip_rip_log *log;  /* NULL: none */
    char *log_path;       /* NULL: none */
    char *cue_text;
    /* The disc's TOC: the log's, or else the cue sheet's. */
    madrip_toc toc;
    bool toc_from_log;
    /* The log beside the cue sheet (find_log) is another ripper's: left
     * out, log and log_path NULL. */
    bool foreign_log;
    /* Files taken by their track numbers, none being there by the cue
     * sheet's names. */
    int renamed;
    /* The log's checksum line against the rest, when there is a log. */
    madrip_rip_log_check log_check;
};

/* Read @cue's rip: the log at @log_path, or with @find_log the one beside
 * the cue sheet named as it, if there is one; its files probed and
 * placed on the timeline; the disc's TOC. */
madrip_status ripfiles_load(const madrip_ctx *ctx, const char *cue,
                            const char *log_path, bool find_log,
                            struct ripfiles *rf, madrip_error *err);
void ripfiles_free(struct ripfiles *rf);

/* All of @path, NUL-terminated (*size without the NUL). */
madrip_status ripfiles_read_whole(const char *path, char **out, size_t *size,
                                  madrip_error *err);
void ripfiles_cue_free(struct cue *c);

/* @text, @size bytes, in UTF-8 (malloc'd), if it begins with UTF-16's byte
 * order mark, as Medieval CUE Splitter's cue sheets do; else NULL. */
char *ripfiles_from_utf16(const char *text, size_t size);

/* The cue sheet @text (NUL-terminated, changed) of the file @path, its
 * files named beside it but not opened: for the fuzzer. */
madrip_status ripfiles_parse_cue(const char *path, char *text, struct cue *c,
                                 madrip_error *err);

/* What @cf is (its path, type and has_audio set): its kind, length and
 * where its samples begin. */
madrip_status ripfiles_probe(const madrip_ctx *ctx, struct cue_file *cf,
                             madrip_error *err);

/* All of @cf's samples to @sink, as 16-bit stereo; what it returns, if not
 * MADRIP_OK, stops. */
madrip_status ripfiles_read_file(struct cue_file *cf, madrip_pcm_sink sink,
                                 void *opaque, madrip_error *err);

/* The whole timeline to @sink, in order, with silence where no file is.
 * @sink moves *@pos on, the timeline's frame, by what it is given; a file
 * of 2048-byte sectors is passed over. */
madrip_status ripfiles_walk(struct cue *c, madrip_pcm_sink sink, void *opaque,
                            uint64_t *pos, madrip_error *err);

/* The frame of @c's file @file that the timeline's @frame is: false if it
 * is none of it, but another's or silence. */
bool ripfiles_frame_in(const struct cue *c, int file, uint64_t frame,
                       uint64_t *in_file);

/* The audio track numbered @n in @toc, its position among the audio
 * tracks (from 1) in *nth; NULL if there is none. */
const madrip_track *ripfiles_audio_track(const madrip_toc *toc, int n,
                                         int *nth);

#endif
