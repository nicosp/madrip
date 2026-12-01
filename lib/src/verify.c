/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Verifying a rip from its files.  The cue sheet's FILEs, in order, make
 * a timeline of sectors, the disc's own from where the first begins: a
 * PREGAP before a FILE's first INDEX is silence that no file holds, put
 * before it.  Each audio track is then [INDEX 01, + its length) on it,
 * its length the log's TOC's, or up to the next track's INDEX 01 (or the
 * end) without a log.  The files are read once, in order, each sample
 * going to the checksums of the track it is in.
 */

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef MADRIP_HAVE_FLAC
#include <FLAC/stream_decoder.h>
#endif

#include "compat.h"
#include "internal.h"

#include <madrip/verify.h>

/* ------------------------------------------------------------------ */
/* Text                                                                */
/* ------------------------------------------------------------------ */

static madrip_status read_whole(const char *path, char **out, size_t *size,
                                madrip_error *err)
{
    FILE *f = madrip_fopen(path, "rb");
    if (!f)
        return madrip_set_error(err, MADRIP_ERR_OPEN, "%s: cannot open", path);
    char *buf = NULL;
    size_t len = 0, cap = 0;
    for (;;) {
        if (len + 4096 + 1 > cap) {
            cap = cap ? cap * 2 : 16384;
            char *grown = realloc(buf, cap);
            if (!grown) {
                free(buf);
                fclose(f);
                return madrip_set_error(err, MADRIP_ERR_NO_MEMORY,
                                        "out of memory");
            }
            buf = grown;
        }
        size_t n = fread(buf + len, 1, 4096, f);
        len += n;
        if (n < 4096)
            break;
    }
    bool bad = ferror(f) != 0;
    fclose(f);
    if (bad) {
        free(buf);
        return madrip_set_error(err, MADRIP_ERR_READ, "%s: cannot read", path);
    }
    buf[len] = '\0';
    *out = buf;
    *size = len;
    return MADRIP_OK;
}

/* @data as text with ASCII alone (what the log's numbers and words are);
 * other bytes '?'. */
static char *ascii_text(const unsigned char *d, size_t size)
{
    char *out = malloc(size + 1);
    if (!out)
        return NULL;
    for (size_t i = 0; i < size; i++)
        out[i] = d[i] < 128 && d[i] ? (char)d[i] : '?';
    out[size] = '\0';
    return out;
}

/* The next line of *p (its end, \r\n or \n, cut off), or NULL at the end. */
static char *next_line(char **p)
{
    if (!**p)
        return NULL;
    char *line = *p;
    char *nl = strchr(line, '\n');
    if (nl) {
        *nl = '\0';
        *p = nl + 1;
    } else {
        *p = line + strlen(line);
    }
    size_t n = strlen(line);
    if (n && line[n - 1] == '\r')
        line[n - 1] = '\0';
    return line;
}

static const char *skip_space(const char *s)
{
    while (*s == ' ' || *s == '\t')
        s++;
    return s;
}

static bool parse_hex32(const char *s, uint32_t *v)
{
    uint32_t x = 0;
    int n = 0;
    for (; isxdigit((unsigned char)*s) && n < 9; s++, n++)
        x = x << 4 | (uint32_t)(isdigit((unsigned char)*s)
                                    ? *s - '0'
                                    : tolower((unsigned char)*s) - 'a' + 10);
    if (n != 8)
        return false;
    *v = x;
    return true;
}

/* "Track 7" or "Track  7" alone on its line: the track's number. */
static int track_heading(const char *line)
{
    line = skip_space(line);
    if (strncmp(line, "Track", 5) != 0)
        return 0;
    const char *p = skip_space(line + 5);
    if (p == line + 5 || !isdigit((unsigned char)*p))
        return 0;
    int n = 0;
    for (; isdigit((unsigned char)*p) && n < 1000; p++)
        n = n * 10 + (*p - '0');
    p = skip_space(p);
    return *p || n < 1 || n > MADRIP_MAX_TRACKS ? 0 : n;
}

/* ------------------------------------------------------------------ */
/* Rip logs                                                            */
/* ------------------------------------------------------------------ */

static bool toc_add(madrip_toc *toc, int number, int32_t start,
                    int32_t length, bool audio, int32_t pregap)
{
    if (toc->track_count == MADRIP_MAX_TRACKS || start < 0 || length < 0 ||
        (toc->track_count &&
         number != toc->tracks[toc->track_count - 1].number + 1))
        return false;
    if (!toc->track_count)
        toc->first_track = number;
    madrip_track *t = &toc->tracks[toc->track_count++];
    memset(t, 0, sizeof(*t));
    t->number = number;
    t->start = start;
    t->length = length;
    t->audio = audio;
    t->channels = 2;
    t->pregap = pregap;
    return true;
}

/* madrip's "mm:ss.ff", in sectors; -1 if it is not one ("?"). */
static int32_t duration(const char *s)
{
    int m, sec, f;
    char tail;
    if (sscanf(s, "%d:%d.%d%c", &m, &sec, &f, &tail) != 3 || m < 0 ||
        sec < 0 || f < 0)
        return -1;
    return (m * 60 + sec) * MADRIP_SECTORS_PER_SECOND + f;
}

static void parse_madrip_log(char *text, madrip_rip_log *log)
{
    bool in_toc = false;
    int track = 0;
    for (char *line; (line = next_line(&text));) {
        if (strncmp(line, "Track   Start  Length", 21) == 0) {
            in_toc = true;
            continue;
        }
        if (in_toc) {
            int n, start, length;
            char dur[16], pre[16], type[8];
            if (strncmp(line, "Lead-out", 8) == 0) {
                in_toc = false;
                log->toc.leadout = (int32_t)atol(line + 8);
                log->has_toc = log->toc.track_count > 0 &&
                               log->toc.leadout > 0;
                continue;
            }
            if (sscanf(line, "%d %d %d %15s %15s %7s", &n, &start, &length,
                       dur, pre, type) == 6) {
                int32_t gap = duration(pre);
                if (!toc_add(&log->toc, n, start, length,
                             strcmp(type, "audio") == 0,
                             gap < 0 ? start : start - gap))
                    in_toc = false;
            }
            continue;
        }
        int heading = track_heading(line);
        if (heading && strncmp(skip_space(line), "Track ", 6) == 0 &&
            strlen(line) <= 9) {
            track = heading;
            continue;
        }
        if (!track)
            continue;
        if (strncmp(line, "  CRC32:", 8) == 0 &&
            parse_hex32(skip_space(line + 8), &log->tracks[track].crc32))
            log->tracks[track].has_crc = true;
        else if (strncmp(line, "  Emphasis:", 11) == 0 &&
                 strstr(line, "de-emphasised as written"))
            log->tracks[track].deemphasized = true;
    }
}

madrip_status madrip_rip_log_parse(const void *data, size_t size,
                                   madrip_rip_log *log, madrip_error *err)
{
    if (!log || (!data && size))
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no log or no place for what it says");
    memset(log, 0, sizeof(*log));
    char *text = ascii_text(data, size);
    if (!text)
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    if (strncmp(text, "madrip ", 7) != 0 || !strstr(text, "rip log")) {
        free(text);
        return madrip_set_error(err, MADRIP_ERR_PARSE,
                                "not one of madrip's logs");
    }
    parse_madrip_log(text, log);
    free(text);
    madrip_clear_error(err);
    return MADRIP_OK;
}

/* ------------------------------------------------------------------ */
/* Cue sheets                                                          */
/* ------------------------------------------------------------------ */

enum file_kind { FILE_RAW_LE, FILE_RAW_BE, FILE_WAV, FILE_FLAC, FILE_SKIP };

struct cue_file {
    char *path;            /* as a path to open */
    char type[32];         /* the cue sheet's: WAVE, BINARY... */
    enum file_kind kind;
    uint64_t frames;       /* of audio, or sectors * 588 of data skipped */
    uint64_t data_offset;  /* WAV: where the samples begin */
    int32_t lead;          /* PREGAP silence before it, sectors */
    int32_t base;          /* where it begins on the timeline */
    bool has_index, has_audio, has_data;
    int data_sector_bytes; /* its data tracks' */
};

struct cue_track {
    int number;
    bool audio;
    int sector_bytes;
    int file0, file1;      /* INDEX 00's and 01's files; -1: none */
    int32_t index0, index1; /* sectors into them */
};

struct cue {
    struct cue_file files[MADRIP_MAX_TRACKS + 1];
    int file_count;
    struct cue_track tracks[MADRIP_MAX_TRACKS + 1];
    int track_count;
    int32_t end;           /* of the timeline */
};

static void cue_free(struct cue *c)
{
    for (int i = 0; i < c->file_count; i++)
        free(c->files[i].path);
}

/* The next word of *p, or a "quoted string", in @out. */
static bool cue_word(const char **p, char *out, size_t size)
{
    const char *s = skip_space(*p);
    size_t n = 0;
    if (*s == '"') {
        for (s++; *s && *s != '"'; s++)
            if (n + 1 < size)
                out[n++] = *s;
        if (*s != '"')
            return false;
        s++;
    } else {
        for (; *s && *s != ' ' && *s != '\t'; s++)
            if (n + 1 < size)
                out[n++] = *s;
    }
    out[n] = '\0';
    *p = s;
    return n > 0;
}

static bool cue_msf(const char *s, int32_t *sectors)
{
    int m, sec, f;
    char tail;
    if (sscanf(s, "%d:%d:%d%c", &m, &sec, &f, &tail) != 3 || m < 0 ||
        sec < 0 || sec > 59 || f < 0 || f > 74)
        return false;
    *sectors = (m * 60 + sec) * MADRIP_SECTORS_PER_SECOND + f;
    return true;
}

/* @name relative to the cue sheet's directory, unless absolute. */
static char *beside(const char *cue, const char *name)
{
    bool absolute = name[0] == '/' || name[0] == '\\' ||
                    (isalpha((unsigned char)name[0]) && name[1] == ':');
    const char *slash = NULL;
    for (const char *p = cue; *p; p++)
        if (*p == '/' || *p == '\\')
            slash = p;
    if (absolute || !slash)
        return madrip_strdup(name);
    size_t dl = (size_t)(slash - cue) + 1, nl = strlen(name);
    char *out = malloc(dl + nl + 1);
    if (!out)
        return NULL;
    memcpy(out, cue, dl);
    memcpy(out + dl, name, nl + 1);
    return out;
}

static madrip_status cue_parse(const char *path, char *text, struct cue *c,
                               madrip_error *err)
{
    if ((unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB &&
        (unsigned char)text[2] == 0xBF)
        text += 3;
    int line_no = 0;
    struct cue_track *t = NULL;
    for (char *line; (line = next_line(&text));) {
        line_no++;
        const char *p = line;
        char word[16], arg[1024], kind[32];
        if (!cue_word(&p, word, sizeof(word)))
            continue;
        if (strcmp(word, "FILE") == 0) {
            if (!cue_word(&p, arg, sizeof(arg)) ||
                !cue_word(&p, kind, sizeof(kind)))
                return madrip_set_error(err, MADRIP_ERR_PARSE,
                                        "%s, line %d: FILE without a name "
                                        "or type", path, line_no);
            if (c->file_count == MADRIP_MAX_TRACKS + 1)
                return madrip_set_error(err, MADRIP_ERR_PARSE,
                                        "%s: too many FILEs", path);
            struct cue_file *f = &c->files[c->file_count];
            memset(f, 0, sizeof(*f));
            f->path = beside(path, arg);
            if (!f->path)
                return madrip_set_error(err, MADRIP_ERR_NO_MEMORY,
                                        "out of memory");
            snprintf(f->type, sizeof(f->type), "%s", kind);
            c->file_count++;
        } else if (strcmp(word, "TRACK") == 0) {
            if (!c->file_count)
                return madrip_set_error(err, MADRIP_ERR_PARSE,
                                        "%s, line %d: TRACK before any "
                                        "FILE", path, line_no);
            if (!cue_word(&p, arg, sizeof(arg)) ||
                !cue_word(&p, kind, sizeof(kind)) ||
                c->track_count == MADRIP_MAX_TRACKS + 1)
                return madrip_set_error(err, MADRIP_ERR_PARSE,
                                        "%s, line %d: a TRACK without a "
                                        "number or type", path, line_no);
            int n = atoi(arg);
            if (n < 1 || n > MADRIP_MAX_TRACKS ||
                (c->track_count &&
                 n != c->tracks[c->track_count - 1].number + 1))
                return madrip_set_error(err, MADRIP_ERR_PARSE,
                                        "%s, line %d: track %s out of "
                                        "order", path, line_no, arg);
            t = &c->tracks[c->track_count++];
            memset(t, 0, sizeof(*t));
            t->number = n;
            t->file0 = t->file1 = -1;
            t->audio = strcmp(kind, "AUDIO") == 0;
            const char *slash = strchr(kind, '/');
            t->sector_bytes = t->audio ? 2352 : slash ? atoi(slash + 1) : 0;
            if (t->sector_bytes != 2352 && t->sector_bytes != 2048)
                return madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                                        "%s, line %d: tracks of %s are not "
                                        "read", path, line_no, kind);
            struct cue_file *f = &c->files[c->file_count - 1];
            if (t->audio)
                f->has_audio = true;
            else {
                f->has_data = true;
                f->data_sector_bytes = t->sector_bytes;
            }
        } else if (strcmp(word, "INDEX") == 0 || strcmp(word, "PREGAP") == 0) {
            bool index = word[0] == 'I';
            int32_t at;
            int which = 1;
            if (!t)
                return madrip_set_error(err, MADRIP_ERR_PARSE,
                                        "%s, line %d: %s before any TRACK",
                                        path, line_no, word);
            if (index) {
                if (!cue_word(&p, arg, sizeof(arg)))
                    return madrip_set_error(err, MADRIP_ERR_PARSE,
                                            "%s, line %d: INDEX without a "
                                            "number", path, line_no);
                which = atoi(arg);
            }
            if (!cue_word(&p, arg, sizeof(arg)) || !cue_msf(arg, &at))
                return madrip_set_error(err, MADRIP_ERR_PARSE,
                                        "%s, line %d: not a time: %s", path,
                                        line_no, arg);
            struct cue_file *f = &c->files[c->file_count - 1];
            if (!index) {
                /* Silence no file holds: before this one's samples. */
                if (f->has_index)
                    return madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                                            "%s, line %d: a PREGAP in the "
                                            "middle of a FILE", path,
                                            line_no);
                f->lead += at;
            } else if (which == 0 || which == 1) {
                f->has_index = true;
                if (which == 0) {
                    t->file0 = c->file_count - 1;
                    t->index0 = at;
                } else {
                    t->file1 = c->file_count - 1;
                    t->index1 = at;
                }
            }
        }
        /* The rest (REM, TITLE, FLAGS, ISRC...): not needed here. */
    }
    if (!c->track_count)
        return madrip_set_error(err, MADRIP_ERR_PARSE, "%s: no tracks",
                                path);
    for (int i = 0; i < c->track_count; i++)
        if (c->tracks[i].file1 < 0)
            return madrip_set_error(err, MADRIP_ERR_PARSE,
                                    "%s: track %d has no INDEX 01", path,
                                    c->tracks[i].number);
    return MADRIP_OK;
}

/* ------------------------------------------------------------------ */
/* Audio files                                                         */
/* ------------------------------------------------------------------ */

static uint32_t le32(const unsigned char *b)
{
    return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 |
           (uint32_t)b[3] << 24;
}

static unsigned le16(const unsigned char *b)
{
    return (unsigned)b[0] | (unsigned)b[1] << 8;
}

static madrip_status file_size(FILE *f, const char *path, uint64_t *size,
                               madrip_error *err)
{
    if (fseek(f, 0, SEEK_END) != 0)
        return madrip_set_error(err, MADRIP_ERR_READ, "%s: cannot seek", path);
    long n = ftell(f);
    if (n < 0 || fseek(f, 0, SEEK_SET) != 0)
        return madrip_set_error(err, MADRIP_ERR_READ, "%s: cannot seek", path);
    *size = (uint64_t)n;
    return MADRIP_OK;
}

static madrip_status wav_probe(FILE *f, struct cue_file *cf,
                               madrip_error *err)
{
    unsigned char h[12];
    uint64_t size;
    madrip_status st = file_size(f, cf->path, &size, err);
    if (st != MADRIP_OK)
        return st;
    if (fread(h, 1, 12, f) != 12 || memcmp(h + 8, "WAVE", 4) != 0)
        return madrip_set_error(err, MADRIP_ERR_PARSE, "%s: not a WAV file",
                                cf->path);
    bool fmt_ok = false;
    uint64_t pos = 12;
    for (;;) {
        unsigned char c[8];
        if (fread(c, 1, 8, f) != 8)
            return madrip_set_error(err, MADRIP_ERR_PARSE,
                                    "%s: a WAV file without its samples",
                                    cf->path);
        uint64_t len = le32(c + 4);
        pos += 8;
        if (memcmp(c, "fmt ", 4) == 0) {
            unsigned char b[40] = {0};
            size_t want = len < sizeof(b) ? (size_t)len : sizeof(b);
            if (len < 16 || fread(b, 1, want, f) != want)
                return madrip_set_error(err, MADRIP_ERR_PARSE,
                                        "%s: a WAV file's format is cut "
                                        "short", cf->path);
            unsigned format = le16(b);
            if (format == 0xFFFE && len >= 40)
                format = le16(b + 24); /* WAVE_FORMAT_EXTENSIBLE's */
            fmt_ok = format == 1 && le16(b + 2) == 2 &&
                     le32(b + 4) == 44100 && le16(b + 14) == 16;
            if (!fmt_ok)
                return madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                                        "%s: not CD audio (16-bit stereo "
                                        "PCM at 44100 Hz)", cf->path);
            if (fseek(f, (long)(pos + len + (len & 1)), SEEK_SET) != 0)
                return madrip_set_error(err, MADRIP_ERR_READ, "%s: cannot seek",
                                        cf->path);
        } else if (memcmp(c, "data", 4) == 0) {
            if (!fmt_ok)
                return madrip_set_error(err, MADRIP_ERR_PARSE,
                                        "%s: samples before their format",
                                        cf->path);
            if (len > size - pos)
                len = size - pos; /* streamed: a size not filled in */
            cf->data_offset = pos;
            cf->frames = len / 4;
            cf->kind = FILE_WAV;
            return MADRIP_OK;
        } else if (fseek(f, (long)(pos + len + (len & 1)), SEEK_SET) != 0) {
            return madrip_set_error(err, MADRIP_ERR_READ, "%s: cannot seek",
                                    cf->path);
        }
        pos += len + (len & 1);
    }
}

#ifdef MADRIP_HAVE_FLAC
struct flac_client {
    struct cue_file *cf;
    bool not_cd;
    uint64_t total;
    /* Reading: the samples, as 16-bit stereo, to the sink. */
    int (*sink)(void *opaque, const int16_t *samples, size_t frames);
    void *opaque;
    int16_t *buf;
    size_t buf_frames;
    bool stopped;
};

static void flac_metadata(const FLAC__StreamDecoder *d,
                          const FLAC__StreamMetadata *m, void *opaque)
{
    (void)d;
    struct flac_client *c = opaque;
    if (m->type != FLAC__METADATA_TYPE_STREAMINFO)
        return;
    const FLAC__StreamMetadata_StreamInfo *si = &m->data.stream_info;
    c->not_cd = si->channels != 2 || si->bits_per_sample != 16 ||
                si->sample_rate != 44100;
    c->total = si->total_samples;
}

static FLAC__StreamDecoderWriteStatus
flac_write(const FLAC__StreamDecoder *d, const FLAC__Frame *frame,
           const FLAC__int32 *const buffer[], void *opaque)
{
    (void)d;
    struct flac_client *c = opaque;
    size_t n = frame->header.blocksize;
    if (!c->sink)
        return FLAC__STREAM_DECODER_WRITE_STATUS_CONTINUE;
    if (frame->header.channels != 2 || frame->header.bits_per_sample != 16)
        return FLAC__STREAM_DECODER_WRITE_STATUS_ABORT;
    if (n > c->buf_frames) {
        int16_t *grown = realloc(c->buf, n * 4);
        if (!grown)
            return FLAC__STREAM_DECODER_WRITE_STATUS_ABORT;
        c->buf = grown;
        c->buf_frames = n;
    }
    for (size_t i = 0; i < n; i++) {
        c->buf[2 * i] = (int16_t)buffer[0][i];
        c->buf[2 * i + 1] = (int16_t)buffer[1][i];
    }
    if (c->sink(c->opaque, c->buf, n) != 0) {
        c->stopped = true;
        return FLAC__STREAM_DECODER_WRITE_STATUS_ABORT;
    }
    return FLAC__STREAM_DECODER_WRITE_STATUS_CONTINUE;
}

static void flac_error(const FLAC__StreamDecoder *d,
                       FLAC__StreamDecoderErrorStatus status, void *opaque)
{
    (void)d;
    (void)status;
    (void)opaque;
}

/* Open @cf's FLAC file: its STREAMINFO read; then, with a sink, all of
 * it, checking its MD5. */
static madrip_status flac_run(struct cue_file *cf, struct flac_client *c,
                              madrip_error *err)
{
    FILE *f = madrip_fopen(cf->path, "rb");
    if (!f)
        return madrip_set_error(err, MADRIP_ERR_OPEN, "%s: cannot open",
                                cf->path);
    FLAC__StreamDecoder *d = FLAC__stream_decoder_new();
    if (!d) {
        fclose(f);
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    }
    FLAC__stream_decoder_set_md5_checking(d, c->sink != NULL);
    /* The decoder closes @f. */
    if (FLAC__stream_decoder_init_FILE(d, f, flac_write, flac_metadata,
                                       flac_error, c) !=
        FLAC__STREAM_DECODER_INIT_STATUS_OK) {
        FLAC__stream_decoder_delete(d);
        return madrip_set_error(err, MADRIP_ERR_PARSE,
                                "%s: not a FLAC file", cf->path);
    }
    madrip_status st = MADRIP_OK;
    bool ok = c->sink ? FLAC__stream_decoder_process_until_end_of_stream(d)
                      : FLAC__stream_decoder_process_until_end_of_metadata(d);
    if (c->stopped)
        st = madrip_set_error(err, MADRIP_ERR_CANCELLED, "stopped");
    else if (!ok || c->not_cd)
        st = madrip_set_error(err, c->not_cd ? MADRIP_ERR_UNSUPPORTED
                                             : MADRIP_ERR_PARSE,
                              c->not_cd ? "%s: not CD audio (16-bit "
                                          "stereo at 44100 Hz)"
                                        : "%s: cannot be decoded",
                              cf->path);
    bool md5_ok = FLAC__stream_decoder_finish(d);
    if (st == MADRIP_OK && c->sink && !md5_ok)
        st = madrip_set_error(err, MADRIP_ERR_PARSE,
                              "%s: its audio is not what its MD5 says: the "
                              "file is damaged", cf->path);
    FLAC__stream_decoder_delete(d);
    return st;
}
#endif

/* What @cf is, and how long. */
static madrip_status file_probe(struct cue_file *cf, madrip_error *err)
{
    if (cf->has_data && !cf->has_audio && cf->data_sector_bytes == 2048) {
        FILE *f = madrip_fopen(cf->path, "rb");
        uint64_t size = 0;
        if (!f)
            return madrip_set_error(err, MADRIP_ERR_OPEN, "%s: cannot open",
                                    cf->path);
        madrip_status st = file_size(f, cf->path, &size, err);
        fclose(f);
        cf->kind = FILE_SKIP;
        cf->frames = (size + 2047) / 2048 * MADRIP_FRAMES_PER_SECTOR;
        return st;
    }
    if (cf->has_data && cf->data_sector_bytes != 2352)
        return madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                                "%s: audio and data of 2048-byte sectors "
                                "in one file", cf->path);
    FILE *f = madrip_fopen(cf->path, "rb");
    if (!f)
        return madrip_set_error(err, MADRIP_ERR_OPEN, "%s: cannot open",
                                cf->path);
    unsigned char magic[4] = {0};
    size_t got = fread(magic, 1, 4, f);
    madrip_status st = MADRIP_OK;
    if (got == 4 && memcmp(magic, "RIFF", 4) == 0) {
        rewind(f);
        st = wav_probe(f, cf, err);
        fclose(f);
        return st;
    }
    if (got == 4 && memcmp(magic, "fLaC", 4) == 0) {
        fclose(f);
#ifdef MADRIP_HAVE_FLAC
        struct flac_client c = {cf, false, 0, NULL, NULL, NULL, 0, false};
        if ((st = flac_run(cf, &c, err)) != MADRIP_OK)
            return st;
        if (!c.total)
            return madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                                    "%s: a FLAC file that does not say how "
                                    "long it is", cf->path);
        cf->kind = FILE_FLAC;
        cf->frames = c.total;
        return MADRIP_OK;
#else
        return madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                                "%s: this build of madrip reads no FLAC",
                                cf->path);
#endif
    }
    bool binary = strcmp(cf->type, "BINARY") == 0;
    if (binary || strcmp(cf->type, "MOTOROLA") == 0) {
        uint64_t size = 0;
        st = file_size(f, cf->path, &size, err);
        fclose(f);
        cf->kind = binary ? FILE_RAW_LE : FILE_RAW_BE;
        cf->frames = size / 4;
        return st;
    }
    fclose(f);
    return madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                            "%s: not WAV, FLAC or raw audio (a lossy file's "
                            "audio is not the disc's, and cannot be "
                            "verified)", cf->path);
}

/* All of @cf's samples to @sink. */
static madrip_status file_read(struct cue_file *cf,
                               int (*sink)(void *, const int16_t *, size_t),
                               void *opaque, madrip_error *err)
{
#ifdef MADRIP_HAVE_FLAC
    if (cf->kind == FILE_FLAC) {
        struct flac_client c = {cf, false, 0, sink, opaque, NULL, 0, false};
        madrip_status st = flac_run(cf, &c, err);
        free(c.buf);
        return st;
    }
#endif
    FILE *f = madrip_fopen(cf->path, "rb");
    if (!f)
        return madrip_set_error(err, MADRIP_ERR_OPEN, "%s: cannot open",
                                cf->path);
    if (cf->data_offset && fseek(f, (long)cf->data_offset, SEEK_SET) != 0) {
        fclose(f);
        return madrip_set_error(err, MADRIP_ERR_READ, "%s: cannot seek",
                                cf->path);
    }
    enum { CHUNK = 4096 };
    unsigned char raw[CHUNK * 4];
    int16_t samples[CHUNK * 2];
    uint64_t left = cf->frames;
    madrip_status st = MADRIP_OK;
    while (left && st == MADRIP_OK) {
        size_t want = left < CHUNK ? (size_t)left : CHUNK;
        size_t got = fread(raw, 4, want, f);
        if (got != want) {
            st = madrip_set_error(err, MADRIP_ERR_READ, "%s: cut short",
                                  cf->path);
            break;
        }
        for (size_t i = 0; i < got * 2; i++) {
            unsigned v = cf->kind == FILE_RAW_BE
                             ? (unsigned)raw[2 * i + 1] |
                                   (unsigned)raw[2 * i] << 8
                             : (unsigned)raw[2 * i] |
                                   (unsigned)raw[2 * i + 1] << 8;
            samples[i] = (int16_t)(v >= 0x8000 ? (int)v - 0x10000 : (int)v);
        }
        if (sink(opaque, samples, got) != 0)
            st = madrip_set_error(err, MADRIP_ERR_CANCELLED, "stopped");
        left -= got;
    }
    fclose(f);
    return st;
}

/* ------------------------------------------------------------------ */
/* Verifying                                                           */
/* ------------------------------------------------------------------ */

void madrip_files_options_init(madrip_files_options *o)
{
    memset(o, 0, sizeof(*o));
    o->verify[0] = MADRIP_VERIFY_ACCURATERIP;
    o->verify[1] = MADRIP_VERIFY_CTDB;
    o->verify_count = 2;
    o->find_log = true;
}

void madrip_files_report_free(madrip_files_report *r)
{
    if (!r)
        return;
    for (size_t i = 0; i < r->count; i++)
        free(r->tracks[i].path);
    free(r->log_path);
    free(r);
}

/* A track's span on the timeline, in frames, and its checksums. */
struct span {
    uint64_t from, to;
    madrip_checksum sum;
    shift_capture cap;  /* for other pressings */
    int nth;            /* among the audio tracks, from 1 */
    madrip_file_track *track;
};

struct pass {
    struct span *spans;
    int count, at;
    uint64_t pos;          /* frames into the timeline */
    uint64_t total;
    const madrip_files_options *o;
};

static int feed(void *opaque, const int16_t *samples, size_t frames)
{
    struct pass *p = opaque;
    if (p->o->cancel && p->o->cancel(p->o->cancel_opaque))
        return 1;
    uint64_t pos = p->pos, end = pos + frames;
    while (pos < end && p->at < p->count) {
        struct span *s = &p->spans[p->at];
        if (pos >= s->to) {
            p->at++;
            continue;
        }
        if (end <= s->from)
            break;
        uint64_t a = pos > s->from ? pos : s->from;
        uint64_t b = end < s->to ? end : s->to;
        madrip_checksum_sink(&s->sum, samples + 2 * (a - p->pos),
                             (size_t)(b - a));
        shift_capture_sink(&s->cap, samples + 2 * (a - p->pos),
                           (size_t)(b - a));
        pos = b;
    }
    p->pos = end;
    if (p->o->progress &&
        !p->o->progress(p->o->progress_opaque, p->pos, p->total))
        return 1;
    return 0;
}

static madrip_status feed_silence(struct pass *p, uint64_t frames,
                                  madrip_error *err)
{
    static const int16_t zeros[2 * 1024] = {0};
    while (frames) {
        size_t n = frames < 1024 ? (size_t)frames : 1024;
        if (feed(p, zeros, n) != 0)
            return madrip_set_error(err, MADRIP_ERR_CANCELLED, "stopped");
        frames -= n;
    }
    return MADRIP_OK;
}

/* The audio track numbered @n in @toc, its position among the audio
 * tracks (from 1) in *nth. */
static const madrip_track *audio_track(const madrip_toc *toc, int n,
                                       int *nth)
{
    int count = 0;
    for (int i = 0; i < toc->track_count; i++) {
        count += toc->tracks[i].audio;
        if (toc->tracks[i].number == n) {
            *nth = count;
            return toc->tracks[i].audio ? &toc->tracks[i] : NULL;
        }
    }
    return NULL;
}

/* The disc's TOC from the cue sheet alone: its tracks where it has them,
 * the lead-out at its end. */
static void toc_from_cue(const struct cue *c, madrip_toc *toc)
{
    memset(toc, 0, sizeof(*toc));
    for (int i = 0; i < c->track_count; i++) {
        const struct cue_track *t = &c->tracks[i];
        int32_t start = c->files[t->file1].base + t->index1;
        int32_t next = i + 1 < c->track_count
                           ? c->files[c->tracks[i + 1].file1].base +
                                 c->tracks[i + 1].index1
                           : c->end;
        int32_t pregap = t->file0 >= 0 ? c->files[t->file0].base + t->index0
                                       : start;
        toc_add(toc, t->number, start, next - start, t->audio, pregap);
    }
    toc->leadout = c->end;
}

static madrip_status ask_databases(madrip_ctx *ctx,
                                   const madrip_files_options *o,
                                   madrip_files_report *r,
                                   madrip_accuraterip **ar, madrip_ctdb **ctdb,
                                   madrip_error *err)
{
    for (int i = 0; i < o->verify_count; i++) {
        madrip_error e;
        madrip_status st;
        if (o->verify[i] == MADRIP_VERIFY_ACCURATERIP) {
            st = madrip_accuraterip_fetch(ctx, &r->toc, o->accuraterip_server,
                                          o->cancel, o->cancel_opaque, ar, &e);
            if (st == MADRIP_ERR_CANCELLED)
                return madrip_set_error(err, st, "%s", e.message);
            r->accuraterip = st != MADRIP_OK ? MADRIP_DB_UNREACHABLE
                             : madrip_accuraterip_pressings(*ar)
                                 ? MADRIP_DB_KNOWN
                                 : MADRIP_DB_UNKNOWN;
            if (st != MADRIP_OK)
                snprintf(r->accuraterip_problem,
                         sizeof(r->accuraterip_problem), "%s", e.message);
        } else if (o->verify[i] == MADRIP_VERIFY_CTDB) {
            st = madrip_ctdb_fetch(ctx, &r->toc, o->ctdb_server, o->cancel,
                                   o->cancel_opaque, ctdb, &e);
            if (st == MADRIP_ERR_CANCELLED)
                return madrip_set_error(err, st, "%s", e.message);
            r->ctdb = st != MADRIP_OK              ? MADRIP_DB_UNREACHABLE
                      : madrip_ctdb_entries(*ctdb) ? MADRIP_DB_KNOWN
                                                   : MADRIP_DB_UNKNOWN;
            if (st != MADRIP_OK)
                snprintf(r->ctdb_problem, sizeof(r->ctdb_problem), "%s",
                         e.message);
        }
    }
    return MADRIP_OK;
}

/* The neighbours' samples: the spans before and after @i, if they touch
 * it, as they were kept. */
static void neighbours(struct span *spans, int count, int i)
{
    shift_capture *c = &spans[i].cap;
    if (i > 0 && spans[i - 1].to == spans[i].from) {
        const shift_capture *p = &spans[i - 1].cap;
        if (p->frames >= SHIFT_RANGE + 1 && p->edge >= SHIFT_RANGE + 1) {
            for (uint64_t k = 0; k <= SHIFT_RANGE; k++) {
                uint64_t pos = p->frames - SHIFT_RANGE + k; /* from 1 */
                c->before[k] = p->tail[(pos - 1) % p->edge];
            }
            c->has_before = true;
        }
    }
    if (i + 1 < count && spans[i].to == spans[i + 1].from) {
        const shift_capture *nx = &spans[i + 1].cap;
        if (nx->edge >= SHIFT_RANGE + 1) {
            memcpy(c->after, nx->head, (SHIFT_RANGE + 1) * sizeof(uint32_t));
            c->has_after = true;
        }
    }
}

static bool other_pressing(const struct span *s, madrip_verify_method m,
                           const madrip_accuraterip *ar,
                           const madrip_ctdb *ctdb, madrip_file_track *t)
{
    shift_result found;
    if (m == MADRIP_VERIFY_ACCURATERIP)
        shift_search_ar(&s->cap, t->sums.accuraterip_v1, ar, s->nth, &found);
    else
        shift_search_ctdb(&s->cap, ctdb, s->nth, &found);
    if (!found.found)
        return false;
    t->shifted = true;
    t->shift = found.shift;
    t->shift_confidence = found.confidence;
    t->shift_total = found.total;
    return true;
}

static void judge(const madrip_files_options *o, const madrip_toc *toc,
                  const madrip_accuraterip *ar, const madrip_ctdb *ctdb,
                  madrip_files_report *r, const struct span *s)
{
    madrip_file_track *t = s->track;
    int nth = 0;
    audio_track(toc, t->number, &nth);
    if (t->in_log && !t->deemphasized) {
        t->log_matches = t->log_crc32 == t->sums.crc32;
        r->log_mismatches += !t->log_matches;
    }
    if (t->deemphasized) {
        r->deemphasized++;
        return;
    }
    for (int i = 0; i < o->verify_count && !t->verified; i++) {
        madrip_verify_method m = o->verify[i];
        if (m == MADRIP_VERIFY_ACCURATERIP && ar &&
            madrip_accuraterip_pressings(ar)) {
            madrip_accuraterip_verify(ar, nth, &t->sums, &t->ar);
            t->ar_checked = true;
            t->verified = t->ar.accurate ||
                          (t->ar.in_database && !t->ar.silent &&
                           other_pressing(s, m, ar, ctdb, t));
        } else if (m == MADRIP_VERIFY_CTDB && ctdb &&
                   madrip_ctdb_entries(ctdb)) {
            madrip_ctdb_verify(ctdb, nth, t->sums.ctdb_crc32, &t->ctdb);
            t->ctdb_checked = true;
            t->verified = t->ctdb.accurate ||
                          (t->ctdb.in_database &&
                           other_pressing(s, m, ar, ctdb, t));
        }
        if (t->verified)
            t->verified_by = m;
    }
    r->verified += t->verified;
}

madrip_status madrip_verify_files(madrip_ctx *ctx,
                                  const madrip_files_options *o,
                                  madrip_files_report **report,
                                  madrip_error *err)
{
    if (!ctx || !o || !o->cue || !report)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no context, cue sheet or place for the "
                                "report");
    *report = NULL;
    madrip_files_report *r = calloc(1, sizeof(*r));
    struct cue *c = calloc(1, sizeof(*c));
    madrip_rip_log *log = calloc(1, sizeof(*log));
    struct span *spans = calloc(MADRIP_MAX_TRACKS, sizeof(*spans));
    madrip_accuraterip *ar = NULL;
    madrip_ctdb *ctdb = NULL;
    char *text = NULL;
    size_t size;
    madrip_status st = MADRIP_OK;
    if (!r || !c || !spans || !log) {
        st = madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
        goto done;
    }

    /* The log: the one given, or the one beside the cue sheet. */
    if (o->log) {
        r->log_path = madrip_strdup(o->log);
    } else if (o->find_log) {
        size_t n = strlen(o->cue);
        if (n > 4 && (strcmp(o->cue + n - 4, ".cue") == 0 ||
                      strcmp(o->cue + n - 4, ".CUE") == 0) &&
            (r->log_path = malloc(n + 1))) {
            memcpy(r->log_path, o->cue, n - 4);
            memcpy(r->log_path + n - 4, ".log", 5);
            FILE *f = madrip_fopen(r->log_path, "rb");
            if (f)
                fclose(f);
            else {
                free(r->log_path);
                r->log_path = NULL;
            }
        }
    }
    if (!r->log_path) {
        free(log);
        log = NULL;
    } else {
        if ((st = read_whole(r->log_path, &text, &size, err)) != MADRIP_OK)
            goto done;
        st = madrip_rip_log_parse(text, size, log, err);
        free(text);
        text = NULL;
        if (st != MADRIP_OK) {
            char why[256];
            snprintf(why, sizeof(why), "%s", err ? err->message : "");
            madrip_set_error(err, st, "%s: %s", r->log_path, why);
            goto done;
        }
    }

    /* The cue sheet, and how long each of its files is. */
    if ((st = read_whole(o->cue, &text, &size, err)) != MADRIP_OK ||
        (st = cue_parse(o->cue, text, c, err)) != MADRIP_OK)
        goto done;
    int32_t pos = 0;
    for (int i = 0; i < c->file_count; i++) {
        struct cue_file *f = &c->files[i];
        if ((st = file_probe(f, err)) != MADRIP_OK)
            goto done;
        f->base = pos + f->lead;
        pos = f->base +
              (int32_t)((f->frames + MADRIP_FRAMES_PER_SECTOR - 1) /
                        MADRIP_FRAMES_PER_SECTOR);
    }
    c->end = pos;

    /* The disc's TOC: the log's, where the cue sheet's tracks begin
     * where it says (all moved alike, if the files start later). */
    int32_t shift = 0;
    if (log && log->has_toc) {
        r->toc = log->toc;
        r->toc_from_log = true;
        bool first = true;
        for (int i = 0; i < c->track_count; i++) {
            const struct cue_track *t = &c->tracks[i];
            int32_t at = c->files[t->file1].base + t->index1;
            int nth;
            const madrip_track *k = audio_track(&r->toc, t->number, &nth);
            if (!t->audio)
                continue;
            if (!k) {
                st = madrip_set_error(err, MADRIP_ERR_PARSE,
                                      "track %d is audio in the cue sheet, "
                                      "not in the log's TOC", t->number);
                goto done;
            }
            if (first)
                shift = k->start - at;
            first = false;
            if (k->start != at + shift) {
                st = madrip_set_error(err, MADRIP_ERR_PARSE,
                                      "the cue sheet and the log do not "
                                      "agree where track %d begins",
                                      t->number);
                goto done;
            }
        }
    } else {
        toc_from_cue(c, &r->toc);
    }

    /* The tracks to check: the cue sheet's audio ones, as long as the TOC
     * says; in the files, all of them. */
    int first_audio = 0, last_audio = 0;
    for (int i = 0; i < r->toc.track_count; i++)
        if (r->toc.tracks[i].audio) {
            if (!first_audio)
                first_audio = r->toc.tracks[i].number;
            last_audio = r->toc.tracks[i].number;
        }
    int count = 0;
    for (int i = 0; i < c->track_count; i++) {
        const struct cue_track *t = &c->tracks[i];
        if (!t->audio)
            continue;
        int nth;
        const madrip_track *k = audio_track(&r->toc, t->number, &nth);
        if (!k)
            continue;
        int32_t at = c->files[t->file1].base + t->index1;
        if (at + k->length > c->end) {
            st = madrip_set_error(err, MADRIP_ERR_PARSE,
                                  "the files end before track %d does",
                                  t->number);
            goto done;
        }
        madrip_file_track *ft = &r->tracks[count];
        ft->number = t->number;
        ft->path = madrip_strdup(c->files[t->file1].path);
        if (!ft->path) {
            st = madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
            goto done;
        }
        if (log) {
            ft->in_log = log->tracks[t->number].has_crc;
            ft->log_crc32 = log->tracks[t->number].crc32;
            ft->deemphasized = log->tracks[t->number].deemphasized;
        }
        struct span *s = &spans[count];
        uint64_t frames = (uint64_t)k->length * MADRIP_FRAMES_PER_SECTOR;
        s->from = (uint64_t)at * MADRIP_FRAMES_PER_SECTOR;
        s->to = s->from + frames;
        s->track = ft;
        madrip_checksum_init(&s->sum, frames, t->number == first_audio,
                             t->number == last_audio);
        uint64_t skip_start, skip_end;
        madrip_ctdb_track_window(&r->toc, nth, &skip_start, &skip_end);
        madrip_checksum_set_ctdb(&s->sum, skip_start, skip_end);
        s->nth = nth;
        if (shift_capture_init(&s->cap, frames, t->number == first_audio,
                               t->number == last_audio, skip_start,
                               skip_end) != MADRIP_OK) {
            count++;
            st = madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
            goto done;
        }
        count++;
    }
    r->count = (size_t)count;
    if (!count) {
        st = madrip_set_error(err, MADRIP_ERR_PARSE,
                              "%s: no audio tracks to check", o->cue);
        goto done;
    }

    if ((st = ask_databases(ctx, o, r, &ar, &ctdb, err)) != MADRIP_OK)
        goto done;

    /* One pass over the files. */
    struct pass p = {spans, count, 0, 0, (uint64_t)c->end *
                                             MADRIP_FRAMES_PER_SECTOR, o};
    for (int i = 0; i < c->file_count && st == MADRIP_OK; i++) {
        struct cue_file *f = &c->files[i];
        uint64_t base = (uint64_t)f->base * MADRIP_FRAMES_PER_SECTOR;
        if (base > p.pos)
            st = feed_silence(&p, base - p.pos, err);
        if (st != MADRIP_OK)
            break;
        if (f->kind == FILE_SKIP)
            p.pos += f->frames;
        else
            st = file_read(f, feed, &p, err);
    }
    if (st != MADRIP_OK)
        goto done;
    for (int i = 0; i < count; i++) {
        madrip_checksum_result(&spans[i].sum, &spans[i].track->sums);
        neighbours(spans, count, i);
        judge(o, &r->toc, ar, ctdb, r, &spans[i]);
    }
    *report = r;
    r = NULL;
    madrip_clear_error(err);

done:
    free(text);
    madrip_files_report_free(r);
    if (c)
        cue_free(c);
    free(c);
    free(log);
    for (int i = 0; spans && i < MADRIP_MAX_TRACKS; i++)
        shift_capture_free(&spans[i].cap);
    free(spans);
    madrip_accuraterip_free(ar);
    madrip_ctdb_free(ctdb);
    return st;
}
