/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A rip from its files: its log, its cue sheet and the audio files it
 * names, read for madrip verify and madrip repair.  The cue sheet's
 * FILEs, in order, make a timeline of sectors, the disc's own from where
 * the first begins: a PREGAP before a track's first INDEX, or a POSTGAP
 * after its last, is silence that no file holds, put there.  Each audio
 * track is then [INDEX 01, +
 * its length) on it, its length the log's TOC's, or up to the next
 * track's INDEX 01 (or the end) without a log.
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
#include "codecs.h"
#include "http.h" /* starts_nocase() */
#include "id3.h"
#include "ripfiles.h"
#include "alac.h"
#ifdef MADRIP_HAVE_WAVPACK
#include "wvpack.h"
#endif
#include <madrip/core.h>
#include <madrip/verify.h>

/* ------------------------------------------------------------------ */
/* Text                                                                */
/* ------------------------------------------------------------------ */

madrip_status ripfiles_read_whole(const char *path, char **out, size_t *size,
                                  madrip_error *err)
{
    FILE *f = madrip_fopen(path, "rb");
    if (!f)
        return madrip_fail_file(err, MADRIP_ERR_OPEN, MADRIP_E_FILE_OPEN,
                                N_("%s: cannot open"), path);
    char *buf = NULL;
    size_t len = 0, cap = 0;
    for (;;) {
        if (len + 4096 + 1 > cap) {
            cap = cap ? cap * 2 : 16384;
            char *grown = realloc(buf, cap);
            if (!grown) {
                free(buf);
                fclose(f);
                return madrip_fail_memory(err);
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
        return madrip_fail(err, MADRIP_ERR_READ, MADRIP_E_FILE_READ,
                           N_("%s: cannot read"), path);
    }
    buf[len] = '\0';
    *out = buf;
    *size = len;
    return MADRIP_OK;
}

/* @data as text: the log is UTF-8 (its file names are the rip's), so that
 * is kept; a NUL, or a byte of no UTF-8 sequence, is '?'. */
static char *log_text(const unsigned char *d, size_t size)
{
    char *out = malloc(size + 1);
    if (!out)
        return NULL;
    for (size_t i = 0; i < size;) {
        size_t n = d[i] ? madrip_utf8_sequence(d + i, size - i) : 0;
        if (!n) {
            out[i++] = '?';
            continue;
        }
        memcpy(out + i, d + i, n);
        i += n;
    }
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
                                    : madrip_ascii_tolower((unsigned char)*s) -
                                          'a' + 10);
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

static bool toc_add(madrip_toc *toc, int number, int32_t start, int32_t length,
                    bool audio, int32_t pregap)
{
    if (toc->track_count == MADRIP_MAX_TRACKS || start < 0 ||
        start > MADRIP_MAX_SECTORS || length < 0 ||
        length > MADRIP_MAX_SECTORS - start ||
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
/* "M:SS" then @sep then "FF" (frames), nothing after: in sectors, or -1.
 * Digits are read by hand: sscanf's %d is undefined past INT_MAX, and
 * minutes are kept to what a disc (or an image) can have, so that the
 * sum cannot overflow. */
static int32_t time_sectors(const char *s, char sep, int max_frames)
{
    long part[3] = {0, 0, 0};
    for (int i = 0; i < 3; i++) {
        int digits = 0;
        while (*s >= '0' && *s <= '9' && digits < 5) {
            part[i] = part[i] * 10 + (*s++ - '0');
            digits++;
        }
        if (!digits || (i == 0 && *s != ':') || (i == 1 && *s != sep) ||
            (i == 2 && *s))
            return -1;
        if (i < 2)
            s++;
    }
    if (part[0] > 9999 || part[1] > 59 || part[2] > max_frames)
        return -1;
    return (int32_t)((part[0] * 60 + part[1]) * MADRIP_SECTORS_PER_SECOND +
                     part[2]);
}

static int32_t duration(const char *s)
{
    return time_sectors(s, '.', 74);
}

/* A data track's heading, "Track NN (data, Mode 1)": NN, or 0. */
static int data_heading(const char *line, int *mode)
{
    int n = 0;
    const char *p = line;
    if (strncmp(p, "Track ", 6) != 0)
        return 0;
    for (p += 6; isdigit((unsigned char)*p) && n < 1000; p++)
        n = n * 10 + (*p - '0');
    if (strncmp(p, " (data", 6) != 0 || n < 1 || n > MADRIP_MAX_TRACKS)
        return 0;
    *mode = strstr(p, "Mode 1") ? 1 : strstr(p, "Mode 2") ? 2 : 0;
    return n;
}

static void parse_madrip_log(char *text, madrip_rip_log *log)
{
    bool in_toc = false;
    int track = 0, data = 0;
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
                int leadout = 0;
                if (sscanf(line + 8, "%9d", &leadout) == 1 && leadout > 0 &&
                    leadout <= MADRIP_MAX_SECTORS) {
                    log->toc.leadout = leadout;
                    log->has_toc = log->toc.track_count > 0;
                }
                continue;
            }
            /* 9 digits: %d is undefined past INT_MAX. */
            if (sscanf(line, "%9d %9d %9d %15s %15s %7s", &n, &start, &length,
                       dur, pre, type) == 6) {
                int32_t gap = duration(pre);
                /* The first track's counts the two seconds before sector
                 * 0 (logs before that did not: less than them is one). */
                if (log->toc.track_count == 0 && gap >= MADRIP_LEAD_IN_SECTORS)
                    gap -= MADRIP_LEAD_IN_SECTORS;
                if (!toc_add(&log->toc, n, start, length,
                             strcmp(type, "audio") == 0,
                             gap < 0 ? start : start - gap))
                    in_toc = false;
            }
            continue;
        }
        int heading = track_heading(line), mode = 0;
        if (heading && strncmp(skip_space(line), "Track ", 6) == 0 &&
            strlen(line) <= 9) {
            track = heading;
            data = 0;
            continue;
        }
        if ((heading = data_heading(line, &mode))) {
            /* Its lines are its own, not the audio track's before it. */
            track = 0;
            data = heading;
            log->data[data].kept = true;
            log->data[data].mode = mode;
            continue;
        }
        if (data) {
            if (strncmp(line, "  File:", 7) == 0)
                snprintf(log->data[data].file, sizeof(log->data[data].file),
                         "%s", skip_space(line + 7));
            else if (strncmp(line, "  Read:", 7) == 0)
                log->data[data].raw = strstr(line, "(raw)") != NULL;
            else if (strncmp(line, "  Files:", 8) == 0)
                log->data[data].extracted = true;
            else if (strncmp(line, "  CRC32:", 8) == 0 &&
                     parse_hex32(skip_space(line + 8), &log->data[data].crc32))
                log->data[data].has_crc = true;
            else if (line[0] && line[0] != ' ')
                data = 0;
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

/* Whether @text begins as a log a rip session writes: "madrip 0.1.0, rip
 * log, ..." or "APP VERSION (libmadrip 0.1.0), rip log, ..."
 * (madrip_ctx_set_application()). */
static bool madrip_log_header(const char *text)
{
    const char *end = strchr(text, '\n');
    size_t n = end ? (size_t)(end - text) : strlen(text);
    const char *tag = NULL;
    for (const char *p = text; p + 10 <= text + n; p++)
        if (strncmp(p, ", rip log,", 10) == 0) {
            tag = p;
            break;
        }
    if (!tag)
        return false;
    if (strncmp(text, "madrip ", 7) == 0)
        return true;
    for (const char *p = text; p + 12 <= tag; p++)
        if (strncmp(p, "(libmadrip ", 11) == 0)
            return true;
    return false;
}

madrip_status madrip_log_parse_into(const void *data, size_t size,
                                    madrip_rip_log *log, madrip_error *err)
{
    if (!log || (!data && size))
        return madrip_fail_arguments(err, __func__);
    memset(log, 0, sizeof(*log));
    char *text = log_text(data, size);
    if (!text)
        return madrip_fail_memory(err);
    if (!madrip_log_header(text)) {
        free(text);
        return madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_LOG_NOT_OURS,
                           N_("not one of madrip's logs"));
    }
    parse_madrip_log(text, log);
    free(text);
    madrip_clear_error(err);
    return MADRIP_OK;
}

madrip_rip_log *madrip_log_parse(const void *data, size_t size,
                                 madrip_error *err)
{
    madrip_rip_log *log = malloc(sizeof(*log));
    if (!log) {
        madrip_fail_memory(err);
        return NULL;
    }
    if (madrip_log_parse_into(data, size, log, err) != MADRIP_OK) {
        free(log);
        return NULL;
    }
    return log;
}

/* ------------------------------------------------------------------ */
/* Cue sheets                                                          */
/* ------------------------------------------------------------------ */

void ripfiles_cue_free(struct cue *c)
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
    int32_t v = time_sectors(s, ':', 74);
    if (v < 0)
        return false;
    *sectors = v;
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

char *ripfiles_from_utf16(const char *text, size_t size)
{
    const unsigned char *d = (const unsigned char *)text;
    if (size < 2 ||
        !((d[0] == 0xFF && d[1] == 0xFE) || (d[0] == 0xFE && d[1] == 0xFF)))
        return NULL;
    const size_t low = d[0] == 0xFF ? 0 : 1; /* the low byte's place */
    /* A unit is three bytes at most; a pair of them, four. */
    char *out = malloc(size / 2 * 3 + 1);
    size_t n = 0;
    for (size_t i = 2; out && i + 1 < size; i += 2) {
        uint32_t u = d[i + low] | (uint32_t)d[i + 1 - low] << 8;
        if (u >= 0xD800 && u < 0xDC00 && i + 3 < size) {
            uint32_t v = d[i + 2 + low] | (uint32_t)d[i + 3 - low] << 8;
            if (v >= 0xDC00 && v < 0xE000) {
                u = 0x10000 + ((u - 0xD800) << 10) + (v - 0xDC00);
                i += 2;
            }
        }
        if (!u || (u >= 0xD800 && u < 0xE000))
            u = '?'; /* the text's end, or half a pair */
        if (u < 0x80) {
            out[n++] = (char)u;
        } else if (u < 0x800) {
            out[n++] = (char)(0xC0 | u >> 6);
            out[n++] = (char)(0x80 | (u & 0x3F));
        } else if (u < 0x10000) {
            out[n++] = (char)(0xE0 | u >> 12);
            out[n++] = (char)(0x80 | (u >> 6 & 0x3F));
            out[n++] = (char)(0x80 | (u & 0x3F));
        } else {
            out[n++] = (char)(0xF0 | u >> 18);
            out[n++] = (char)(0x80 | (u >> 12 & 0x3F));
            out[n++] = (char)(0x80 | (u >> 6 & 0x3F));
            out[n++] = (char)(0x80 | (u & 0x3F));
        }
    }
    if (out)
        out[n] = '\0';
    return out;
}

/* The next words of *p, @name and a number from @min to @max. */
static bool cue_field(const char **p, const char *name, int32_t min,
                      int32_t max, int32_t *value)
{
    char word[16];
    if (!cue_word(p, word, sizeof(word)) || strcmp(word, name) != 0 ||
        !cue_word(p, word, sizeof(word)))
        return false;
    int32_t v = 0;
    for (const char *s = word; *s; s++) {
        if (!isdigit((unsigned char)*s) || v > (max - (*s - '0')) / 10)
            return false;
        v = v * 10 + (*s - '0');
    }
    *value = v;
    return v >= min && v <= max;
}

static madrip_status cue_parse(const char *path, char *text, struct cue *c,
                               madrip_error *err)
{
    if ((unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB &&
        (unsigned char)text[2] == 0xBF)
        text += 3;
    int line_no = 0;
    struct cue_track *t = NULL;
    bool left_out = false; /* the track is one no file holds */
    /* PREGAPs' and POSTGAPs' silence, for the next INDEX, or the end; and
     * all of it so far. */
    int32_t silence = 0, all_silence = 0;
    for (char *line; (line = next_line(&text));) {
        line_no++;
        const char *p = line;
        char word[16], arg[1024], kind[32];
        if (!cue_word(&p, word, sizeof(word)))
            continue;
        if (strcmp(word, "FILE") == 0) {
            if (!cue_word(&p, arg, sizeof(arg)) ||
                !cue_word(&p, kind, sizeof(kind)))
                return madrip_fail(
                    err, MADRIP_ERR_PARSE, MADRIP_E_CUE_LINE,
                    N_("%s, line %d: not a cue sheet's line madrip can read"),
                    path, line_no);
            if (c->file_count == MADRIP_MAX_TRACKS + 1)
                return madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_CUE_BAD,
                                   N_("%s: not a cue sheet madrip can read"),
                                   path);
            struct cue_file *f = &c->files[c->file_count];
            memset(f, 0, sizeof(*f));
            f->path = beside(path, arg);
            if (!f->path)
                return madrip_fail_memory(err);
            snprintf(f->type, sizeof(f->type), "%s", kind);
            c->file_count++;
        } else if (strcmp(word, "TRACK") == 0) {
            if (!c->file_count)
                return madrip_fail(
                    err, MADRIP_ERR_PARSE, MADRIP_E_CUE_LINE,
                    N_("%s, line %d: not a cue sheet's line madrip can read"),
                    path, line_no);
            if (!cue_word(&p, arg, sizeof(arg)) ||
                !cue_word(&p, kind, sizeof(kind)) ||
                c->track_count == MADRIP_MAX_TRACKS + 1)
                return madrip_fail(
                    err, MADRIP_ERR_PARSE, MADRIP_E_CUE_LINE,
                    N_("%s, line %d: not a cue sheet's line madrip can read"),
                    path, line_no);
            /* EAC's, of an Enhanced CD's data track, which it does not
             * read: where the audio before it ends, and no more. */
            left_out = strcmp(kind, "MODEx/2xxx") == 0;
            if (left_out)
                continue;
            int n = atoi(arg);
            if (n < 1 || n > MADRIP_MAX_TRACKS ||
                (c->track_count &&
                 n != c->tracks[c->track_count - 1].number + 1))
                return madrip_fail(
                    err, MADRIP_ERR_PARSE, MADRIP_E_CUE_LINE,
                    N_("%s, line %d: not a cue sheet's line madrip can read"),
                    path, line_no);
            t = &c->tracks[c->track_count++];
            memset(t, 0, sizeof(*t));
            t->number = n;
            t->file0 = t->file1 = -1;
            t->session = c->session ? c->session : 1;
            t->audio = strcmp(kind, "AUDIO") == 0;
            t->mode = strncmp(kind, "MODE1", 5) == 0   ? 1
                      : strncmp(kind, "MODE2", 5) == 0 ? 2
                                                       : 0;
            const char *slash = strchr(kind, '/');
            t->sector_bytes = t->audio ? 2352 : slash ? atoi(slash + 1) : 0;
            if (t->sector_bytes != 2352 && t->sector_bytes != 2048)
                return madrip_fail(err, MADRIP_ERR_UNSUPPORTED,
                                   MADRIP_E_CUE_UNSUPPORTED,
                                   N_("%s, line %d: madrip does not read this"),
                                   path, line_no);
            struct cue_file *f = &c->files[c->file_count - 1];
            if (t->audio)
                f->has_audio = true;
            else {
                f->has_data = true;
                f->data_sector_bytes = t->sector_bytes;
            }
        } else if (left_out &&
                   (strcmp(word, "INDEX") == 0 || strcmp(word, "PREGAP") == 0 ||
                    strcmp(word, "POSTGAP") == 0)) {
            continue;
        } else if (strcmp(word, "INDEX") == 0 || strcmp(word, "PREGAP") == 0 ||
                   strcmp(word, "POSTGAP") == 0) {
            bool index = word[0] == 'I';
            int32_t at;
            int which = 1;
            if (!t)
                return madrip_fail(
                    err, MADRIP_ERR_PARSE, MADRIP_E_CUE_LINE,
                    N_("%s, line %d: not a cue sheet's line madrip can read"),
                    path, line_no);
            if (index) {
                if (!cue_word(&p, arg, sizeof(arg)))
                    return madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_CUE_LINE,
                                       N_("%s, line %d: not a cue sheet's line "
                                          "madrip can read"),
                                       path, line_no);
                which = atoi(arg);
            }
            if (!cue_word(&p, arg, sizeof(arg)) || !cue_msf(arg, &at))
                return madrip_fail(
                    err, MADRIP_ERR_PARSE, MADRIP_E_CUE_LINE,
                    N_("%s, line %d: not a cue sheet's line madrip can read"),
                    path, line_no);
            int file = c->file_count - 1;
            struct cue_file *f = &c->files[file];
            if (!index) {
                /* Silence no file holds: a PREGAP's before the track's
                 * first INDEX, a POSTGAP's after its last, one each. */
                bool post = word[1] == 'O';
                if (post ? t->file1 < 0 || t->ended
                         : t->pregap_line || t->ended || t->file0 == file ||
                               t->file1 == file)
                    return madrip_fail(
                        err, MADRIP_ERR_UNSUPPORTED, MADRIP_E_CUE_UNSUPPORTED,
                        N_("%s, line %d: madrip does not read this"), path,
                        line_no);
                if (at > MADRIP_MAX_SECTORS - all_silence)
                    return madrip_fail(
                        err, MADRIP_ERR_PARSE, MADRIP_E_CUE_BAD,
                        N_("%s: not a cue sheet madrip can read"), path);
                silence += at;
                all_silence += at;
                if (post)
                    t->ended = true;
                else
                    t->pregap_line = true;
                if (!post && t->file0 < 0 && t->file1 < 0)
                    t->silence = at;
            } else if (which == 0 || which == 1) {
                /* The files' samples are in the disc's order, and a track
                 * ended has no more. */
                if (t->ended || at < f->last_index)
                    return madrip_fail(
                        err, MADRIP_ERR_PARSE, MADRIP_E_CUE_LINE,
                        N_("%s, line %d: not a cue sheet's line madrip can "
                           "read"),
                        path, line_no);
                if (!f->has_index) {
                    f->lead = silence; /* before all its samples */
                } else if (silence) {
                    if (c->gap_count == MADRIP_MAX_TRACKS + 1)
                        return madrip_fail(
                            err, MADRIP_ERR_PARSE, MADRIP_E_CUE_BAD,
                            N_("%s: not a cue sheet madrip can read"), path);
                    c->gaps[c->gap_count++] =
                        (struct cue_gap){file, at, silence};
                    f->inner += silence;
                }
                silence = 0;
                f->has_index = true;
                f->last_index = at;
                if (which == 0) {
                    t->file0 = file;
                    t->index0 = at + f->inner;
                } else {
                    t->file1 = file;
                    t->index1 = at + f->inner;
                }
            }
        } else if (strcmp(word, "REM") != 0 ||
                   !cue_word(&p, arg, sizeof(arg))) {
            continue; /* TITLE, FLAGS, ISRC...: not needed here */
        } else if (strcmp(arg, "DISCNUMBER") == 0) {
            int n = cue_word(&p, arg, sizeof(arg)) ? atoi(arg) : 0;
            c->disc = n > 0 && n < 100 ? n : 0;
        } else if (strcmp(arg, "DATA") == 0) {
            /* madrip's: a data track no file holds.  Any other remark that
             * begins so is only that. */
            int32_t n;
            struct cue_data d;
            if (c->data_count < MADRIP_MAX_TRACKS &&
                cue_field(&p, "TRACK", 1, MADRIP_MAX_TRACKS, &n) &&
                cue_field(&p, "START", 0, MADRIP_MAX_SECTORS, &d.start) &&
                cue_field(&p, "LENGTH", 1, MADRIP_MAX_SECTORS - d.start,
                          &d.length) &&
                !*skip_space(p)) {
                d.number = (int)n;
                c->data[c->data_count++] = d;
            }
        } else if (strcmp(arg, "SESSION") == 0) {
            /* IsoBuster's, and madrip's: the tracks after it are in that
             * session (an Enhanced CD's data track in the second), after
             * the gap if it is a later one.  REM SESSION 01 before the
             * first track, which IsoBuster writes and madrip does not,
             * changes nothing. */
            int s = cue_word(&p, arg, sizeof(arg)) ? atoi(arg) : 0;
            if (s < 1 || s > 99 || s < c->session || (s > 1 && !c->track_count))
                return madrip_fail(
                    err, MADRIP_ERR_PARSE, MADRIP_E_CUE_LINE,
                    N_("%s, line %d: not a cue sheet's line madrip can read"),
                    path, line_no);
            c->session = s;
        }
        /* The other remarks: not needed here. */
    }
    if (!c->track_count)
        return madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_CUE_BAD,
                           N_("%s: not a cue sheet madrip can read"), path);
    for (int i = 0; i < c->track_count; i++)
        if (c->tracks[i].file1 < 0)
            return madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_CUE_BAD,
                               N_("%s: not a cue sheet madrip can read"), path);
    c->tail = silence;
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
    if (madrip_fseek64(f, 0, SEEK_END) != 0)
        return madrip_fail(err, MADRIP_ERR_READ, MADRIP_E_FILE_READ,
                           N_("%s: cannot read"), path);
    int64_t n = madrip_ftell64(f);
    if (n < 0 || madrip_fseek64(f, 0, SEEK_SET) != 0)
        return madrip_fail(err, MADRIP_ERR_READ, MADRIP_E_FILE_READ,
                           N_("%s: cannot read"), path);
    *size = (uint64_t)n;
    return MADRIP_OK;
}

static madrip_status wav_probe(FILE *f, struct cue_file *cf, madrip_error *err)
{
    unsigned char h[12];
    uint64_t size;
    madrip_status st = file_size(f, cf->path, &size, err);
    if (st != MADRIP_OK)
        return st;
    if (fread(h, 1, 12, f) != 12 || memcmp(h + 8, "WAVE", 4) != 0)
        return madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_FILE_FORMAT,
                           N_("%s: not a %s file madrip can read"), cf->path,
                           "WAV");
    bool fmt_ok = false;
    uint64_t pos = 12;
    for (;;) {
        unsigned char c[8];
        if (fread(c, 1, 8, f) != 8)
            return madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_FILE_DAMAGED,
                               N_("%s: cut short or damaged"), cf->path);
        uint64_t len = le32(c + 4);
        pos += 8;
        if (memcmp(c, "fmt ", 4) == 0) {
            unsigned char b[40] = {0};
            size_t want = len < sizeof(b) ? (size_t)len : sizeof(b);
            if (len < 16 || fread(b, 1, want, f) != want)
                return madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_FILE_DAMAGED,
                                   N_("%s: cut short or damaged"), cf->path);
            unsigned format = le16(b);
            if (format == 0xFFFE && len >= 40)
                format = le16(b + 24); /* WAVE_FORMAT_EXTENSIBLE's */
            fmt_ok = format == 1 && le16(b + 2) == 2 && le32(b + 4) == 44100 &&
                     le16(b + 14) == 16;
            if (!fmt_ok)
                return madrip_fail(
                    err, MADRIP_ERR_UNSUPPORTED, MADRIP_E_FILE_NOT_CD_AUDIO,
                    N_("%s: not CD audio (16-bit stereo at 44100 Hz)"),
                    cf->path);
            if (madrip_fseek64(f, (int64_t)(pos + len + (len & 1)), SEEK_SET) !=
                0)
                return madrip_fail(err, MADRIP_ERR_READ, MADRIP_E_FILE_READ,
                                   N_("%s: cannot read"), cf->path);
        } else if (memcmp(c, "data", 4) == 0) {
            if (!fmt_ok)
                return madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_FILE_DAMAGED,
                                   N_("%s: cut short or damaged"), cf->path);
            if (len > size - pos)
                len = size - pos; /* streamed: a size not filled in */
            cf->data_offset = pos;
            cf->frames = len / 4;
            cf->kind = FILE_WAV;
            return MADRIP_OK;
        } else if (madrip_fseek64(f, (int64_t)(pos + len + (len & 1)),
                                  SEEK_SET) != 0) {
            return madrip_fail(err, MADRIP_ERR_READ, MADRIP_E_FILE_READ,
                               N_("%s: cannot read"), cf->path);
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
    madrip_pcm_sink sink;
    void *opaque;
    int16_t *buf;
    size_t buf_frames;
    bool stopped;
    madrip_error error; /* the sink's, if it stopped */
    uint64_t got;       /* the frames decoded */
    bool bad_frame;     /* one whose CRC is wrong: libFLAC mutes it */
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
    c->got += n;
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
    if (madrip_pcm_feed(c->sink, c->opaque, c->buf, n, &c->error) !=
        MADRIP_OK) {
        c->stopped = true;
        return FLAC__STREAM_DECODER_WRITE_STATUS_ABORT;
    }
    return FLAC__STREAM_DECODER_WRITE_STATUS_CONTINUE;
}

static void flac_error(const FLAC__StreamDecoder *d,
                       FLAC__StreamDecoderErrorStatus status, void *opaque)
{
    (void)d;
    struct flac_client *c = opaque;
    if (status == FLAC__STREAM_DECODER_ERROR_STATUS_FRAME_CRC_MISMATCH)
        c->bad_frame = true;
}

/* Open @cf's FLAC file: its STREAMINFO read; then, with a sink, all of
 * it, checking its MD5. */
static madrip_status flac_run(struct cue_file *cf, struct flac_client *c,
                              madrip_error *err)
{
    FILE *f = madrip_fopen(cf->path, "rb");
    if (!f)
        return madrip_fail_file(err, MADRIP_ERR_OPEN, MADRIP_E_FILE_OPEN,
                                N_("%s: cannot open"), cf->path);
    FLAC__StreamDecoder *d = FLAC__stream_decoder_new();
    if (!d) {
        fclose(f);
        return madrip_fail_memory(err);
    }
    FLAC__stream_decoder_set_md5_checking(d, c->sink != NULL);
    /* The decoder closes @f. */
    if (FLAC__stream_decoder_init_FILE(d, f, flac_write, flac_metadata,
                                       flac_error, c) !=
        FLAC__STREAM_DECODER_INIT_STATUS_OK) {
        FLAC__stream_decoder_delete(d);
        return madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_FILE_FORMAT,
                           N_("%s: not a %s file madrip can read"), cf->path,
                           "FLAC");
    }
    madrip_status st = MADRIP_OK;
    bool ok = c->sink ? FLAC__stream_decoder_process_until_end_of_stream(d)
                      : FLAC__stream_decoder_process_until_end_of_metadata(d);
    if (c->stopped)
        st = madrip_error_forward(err, &c->error);
    else if (!ok || c->not_cd)
        st = (c->not_cd
                  ? madrip_fail(
                        err, MADRIP_ERR_UNSUPPORTED, MADRIP_E_FILE_NOT_CD_AUDIO,
                        N_("%s: not CD audio (16-bit stereo at 44100 Hz)"),
                        cf->path)
                  : madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_FILE_DAMAGED,
                                N_("%s: cut short or damaged"), cf->path));
    bool md5_ok = FLAC__stream_decoder_finish(d);
    if (st == MADRIP_OK && c->sink && !md5_ok)
        st = madrip_fail(
            err, MADRIP_ERR_PARSE, MADRIP_E_FILE_MD5,
            N_("%s: its audio is not what its MD5 says: the file is damaged"),
            cf->path);
    /* A file may have no MD5: its length and its frames' CRCs then say. */
    if (st == MADRIP_OK && c->sink && (c->got != cf->frames || c->bad_frame))
        st = madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_FILE_DAMAGED,
                         N_("%s: cut short or damaged"), cf->path);
    FLAC__stream_decoder_delete(d);
    return st;
}
#endif

/* What @cf is, and how long. */
static uint32_t be32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 |
           p[3];
}

/* An AIFF file: its samples, big-endian, read as a MOTOROLA file's from
 * where SSND has them. */
static madrip_status aiff_probe(FILE *f, struct cue_file *cf, madrip_error *err)
{
    unsigned char h[12];
    uint64_t size;
    madrip_status st = file_size(f, cf->path, &size, err);
    if (st != MADRIP_OK)
        return st;
    if (fread(h, 1, 12, f) != 12 || memcmp(h + 8, "AIFF", 4) != 0)
        return madrip_fail(err, MADRIP_ERR_UNSUPPORTED, MADRIP_E_FILE_FORMAT,
                           N_("%s: not a %s file madrip can read"), cf->path,
                           "AIFF");
    bool comm_ok = false;
    uint64_t pos = 12;
    for (;;) {
        unsigned char c[8];
        if (fread(c, 1, 8, f) != 8)
            return madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_FILE_DAMAGED,
                               N_("%s: cut short or damaged"), cf->path);
        uint64_t len = be32(c + 4);
        pos += 8;
        if (memcmp(c, "COMM", 4) == 0) {
            static const unsigned char rate[10] = {0x40, 0x0e, 0xac, 0x44, 0,
                                                   0,    0,    0,    0,    0};
            unsigned char b[18];
            if (len < 18 || fread(b, 1, 18, f) != 18)
                return madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_FILE_DAMAGED,
                                   N_("%s: cut short or damaged"), cf->path);
            comm_ok = b[0] == 0 && b[1] == 2 && b[6] == 0 && b[7] == 16 &&
                      memcmp(b + 8, rate, 10) == 0;
            if (!comm_ok)
                return madrip_fail(
                    err, MADRIP_ERR_UNSUPPORTED, MADRIP_E_FILE_NOT_CD_AUDIO,
                    N_("%s: not CD audio (16-bit stereo at 44100 Hz)"),
                    cf->path);
        } else if (memcmp(c, "SSND", 4) == 0) {
            unsigned char b[8];
            if (!comm_ok)
                return madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_FILE_DAMAGED,
                                   N_("%s: cut short or damaged"), cf->path);
            if (len < 8 || fread(b, 1, 8, f) != 8)
                return madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_FILE_DAMAGED,
                                   N_("%s: cut short or damaged"), cf->path);
            if (len > size - pos)
                len = size - pos; /* streamed: a size not filled in */
            uint64_t offset = be32(b);
            if (offset > len - 8)
                return madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_FILE_DAMAGED,
                                   N_("%s: cut short or damaged"), cf->path);
            cf->data_offset = pos + 8 + offset;
            cf->frames = (len - 8 - offset) / 4;
            cf->kind = FILE_RAW_BE;
            return MADRIP_OK;
        }
        if (madrip_fseek64(f, (int64_t)(pos + len + (len & 1)), SEEK_SET) != 0)
            return madrip_fail(err, MADRIP_ERR_READ, MADRIP_E_FILE_READ,
                               N_("%s: cannot read"), cf->path);
        pos += len + (len & 1);
    }
}

static madrip_status file_probe(const madrip_ctx *ctx, struct cue_file *cf,
                                madrip_error *err)
{
    if (cf->has_data && !cf->has_audio && cf->data_sector_bytes == 2048) {
        FILE *f = madrip_fopen(cf->path, "rb");
        uint64_t size = 0;
        if (!f)
            return madrip_fail_file(err, MADRIP_ERR_OPEN, MADRIP_E_FILE_OPEN,
                                    N_("%s: cannot open"), cf->path);
        madrip_status st = file_size(f, cf->path, &size, err);
        fclose(f);
        cf->kind = FILE_SKIP;
        cf->frames = (size + 2047) / 2048 * MADRIP_FRAMES_PER_SECTOR;
        return st;
    }
    if (cf->has_data && cf->data_sector_bytes != 2352)
        return madrip_fail(
            err, MADRIP_ERR_UNSUPPORTED, MADRIP_E_DATA_MIXED,
            N_("%s: audio and data of 2048-byte sectors in one file"),
            cf->path);
    FILE *f = madrip_fopen(cf->path, "rb");
    if (!f)
        return madrip_fail_file(err, MADRIP_ERR_OPEN, MADRIP_E_FILE_OPEN,
                                N_("%s: cannot open"), cf->path);
    unsigned char head[MADRIP_DECODER_HEAD] = {0};
    size_t got = fread(head, 1, sizeof(head), f);
    madrip_status st = MADRIP_OK;
    const struct decoder_entry *d = codecs_recognise(ctx, head, got);
    /* A FLAC file with an ID3v2 tag before it, as some programs put:
     * libFLAC passes over it.  Before anything else, it is an MP3's. */
    size_t tag = got >= 10 ? madrip_id3_size(head) : 0;
    if (tag && madrip_fseek64(f, (int64_t)tag, SEEK_SET) == 0) {
        unsigned char after[MADRIP_DECODER_HEAD] = {0};
        size_t n = fread(after, 1, sizeof(after), f);
        const struct decoder_entry *flac = codecs_recognise(ctx, after, n);
        if (flac && flac->builtin == DECODER_FLAC)
            d = flac;
    }
    cf->decoder = NULL;
    if (d && !d->info.lossless) {
        fclose(f);
        return madrip_fail(
            err, MADRIP_ERR_UNSUPPORTED, MADRIP_E_FILE_NOT_LOSSLESS,
            N_("%s: not lossless audio madrip can read (a lossy file's audio "
               "is not the disc's, and cannot be verified)"),
            cf->path);
    }
    if (d && d->builtin == DECODER_OTHER) {
        fclose(f);
        madrip_clear_error(err);
        if ((st = d->cls->probe(d->cls->data, cf->path, &cf->frames, err)) !=
            MADRIP_OK)
            return st;
        cf->kind = FILE_OTHER;
        cf->decoder = d->cls;
        return MADRIP_OK;
    }
    if (d && !d->info.available) {
        fclose(f);
        return madrip_fail(
            err, MADRIP_ERR_UNSUPPORTED, MADRIP_E_BUILT_WITHOUT,
            N_("%s needs %s, and this madrip was built without it"), cf->path,
            d->info.library);
    }
    if (d && (d->builtin == DECODER_WAV || d->builtin == DECODER_AIFF)) {
        rewind(f);
        st = d->builtin == DECODER_WAV ? wav_probe(f, cf, err)
                                       : aiff_probe(f, cf, err);
        fclose(f);
        return st;
    }
    if (d && d->builtin == DECODER_WAVPACK) {
        fclose(f);
#ifdef MADRIP_HAVE_WAVPACK
        if ((st = madrip_wavpack_probe(cf->path, &cf->frames, err)) !=
            MADRIP_OK)
            return st;
        cf->kind = FILE_WAVPACK;
#endif
        return st;
    }
    if (d && d->builtin == DECODER_FLAC) {
        fclose(f);
#ifdef MADRIP_HAVE_FLAC
        struct flac_client c = {.cf = cf};
        if ((st = flac_run(cf, &c, err)) != MADRIP_OK)
            return st;
        if (!c.total)
            return madrip_fail(
                err, MADRIP_ERR_UNSUPPORTED, MADRIP_E_FILE_NO_LENGTH,
                N_("%s: a %s file that does not say how long it is"), cf->path,
                "FLAC");
        cf->kind = FILE_FLAC;
        cf->frames = c.total;
#endif
        return st;
    }
    if (d && d->builtin == DECODER_ALAC) {
        fclose(f);
        if ((st = madrip_alac_probe(cf->path, &cf->frames, err)) != MADRIP_OK)
            return st;
        cf->kind = FILE_ALAC;
        return MADRIP_OK;
    }
    if (fseek(f, 4, SEEK_SET) != 0) {
        fclose(f);
        return madrip_fail(err, MADRIP_ERR_READ, MADRIP_E_FILE_READ,
                           N_("%s: cannot read"), cf->path);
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
    return madrip_fail(
        err, MADRIP_ERR_UNSUPPORTED, MADRIP_E_FILE_NOT_LOSSLESS,
        N_("%s: not lossless audio madrip can read (a lossy file's audio is "
           "not the disc's, and cannot be verified)"),
        cf->path);
}

madrip_status ripfiles_probe(const madrip_ctx *ctx, struct cue_file *cf,
                             madrip_error *err)
{
    return file_probe(ctx, cf, err);
}

/* A program's decoder's samples, counted: what its probe said, no more,
 * no less. */
struct counted {
    madrip_pcm_sink sink;
    void *opaque;
    uint64_t left;
    bool over;
};

static madrip_status counted_feed(void *opaque, const int16_t *samples,
                                  size_t frames, madrip_error *err)
{
    struct counted *c = opaque;
    if (frames > c->left) {
        c->over = true;
        frames = (size_t)c->left;
    }
    c->left -= frames;
    madrip_status st =
        frames ? madrip_pcm_feed(c->sink, c->opaque, samples, frames, err)
               : MADRIP_OK;
    if (st == MADRIP_OK && c->over)
        st = MADRIP_ERR_PARSE; /* the decoder's; the caller says so */
    return st;
}

/* All of @cf's samples to @sink. */
madrip_status ripfiles_parse_cue(const char *path, char *text, struct cue *c,
                                 madrip_error *err)
{
    return cue_parse(path, text, c, err);
}

madrip_status ripfiles_read_file(struct cue_file *cf, madrip_pcm_sink sink,
                                 void *opaque, madrip_error *err)
{
    if (cf->kind == FILE_OTHER) {
        struct counted c = {sink, opaque, cf->frames, false};
        madrip_clear_error(err);
        madrip_status st = cf->decoder->read(cf->decoder->data, cf->path,
                                             counted_feed, &c, err);
        if (c.over || (st == MADRIP_OK && c.left))
            return madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_FILE_DAMAGED,
                               N_("%s: cut short or damaged"), cf->path);
        return st;
    }
    if (cf->kind == FILE_ALAC)
        return madrip_alac_read(cf->path, sink, opaque, err);
#ifdef MADRIP_HAVE_WAVPACK
    if (cf->kind == FILE_WAVPACK)
        return madrip_wavpack_read(cf->path, sink, opaque, err);
#endif
#ifdef MADRIP_HAVE_FLAC
    if (cf->kind == FILE_FLAC) {
        struct flac_client c = {.cf = cf, .sink = sink, .opaque = opaque};
        madrip_status st = flac_run(cf, &c, err);
        free(c.buf);
        return st;
    }
#endif
    FILE *f = madrip_fopen(cf->path, "rb");
    if (!f)
        return madrip_fail_file(err, MADRIP_ERR_OPEN, MADRIP_E_FILE_OPEN,
                                N_("%s: cannot open"), cf->path);
    if (cf->data_offset &&
        madrip_fseek64(f, (int64_t)cf->data_offset, SEEK_SET) != 0) {
        fclose(f);
        return madrip_fail(err, MADRIP_ERR_READ, MADRIP_E_FILE_READ,
                           N_("%s: cannot read"), cf->path);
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
            st = madrip_fail(err, MADRIP_ERR_READ, MADRIP_E_FILE_DAMAGED,
                             N_("%s: cut short or damaged"), cf->path);
            break;
        }
        for (size_t i = 0; i < got * 2; i++) {
            unsigned v =
                cf->kind == FILE_RAW_BE
                    ? (unsigned)raw[2 * i + 1] | (unsigned)raw[2 * i] << 8
                    : (unsigned)raw[2 * i] | (unsigned)raw[2 * i + 1] << 8;
            samples[i] = (int16_t)(v >= 0x8000 ? (int)v - 0x10000 : (int)v);
        }
        st = madrip_pcm_feed(sink, opaque, samples, got, err);
        left -= got;
    }
    fclose(f);
    return st;
}

/* A file's samples put on the timeline, the silence within it between. */
struct placed {
    const struct cue_gap *gap, *end; /* those still to come */
    uint64_t pos;                    /* frames into the file */
    madrip_pcm_sink sink;
    void *opaque;
};

static madrip_status feed_silence(madrip_pcm_sink sink, void *opaque,
                                  uint64_t frames, madrip_error *err)
{
    static const int16_t zeros[2 * 1024] = {0};
    madrip_status st = MADRIP_OK;
    while (frames && st == MADRIP_OK) {
        size_t n = frames < 1024 ? (size_t)frames : 1024;
        st = sink(opaque, zeros, n, err);
        frames -= n;
    }
    return st;
}

static madrip_status placed_feed(void *opaque, const int16_t *samples,
                                 size_t frames, madrip_error *err)
{
    struct placed *p = opaque;
    madrip_status st = MADRIP_OK;
    while (frames && st == MADRIP_OK) {
        size_t n = frames;
        if (p->gap < p->end) {
            uint64_t at = (uint64_t)p->gap->at * MADRIP_FRAMES_PER_SECTOR;
            if (at <= p->pos) {
                st = feed_silence(
                    p->sink, p->opaque,
                    (uint64_t)p->gap->length * MADRIP_FRAMES_PER_SECTOR, err);
                p->gap++;
                continue;
            }
            if (n > at - p->pos)
                n = (size_t)(at - p->pos);
        }
        st = p->sink(p->opaque, samples, n, err);
        samples += 2 * n;
        frames -= n;
        p->pos += n;
    }
    return st;
}

madrip_status ripfiles_walk(struct cue *c, madrip_pcm_sink sink, void *opaque,
                            uint64_t *pos, madrip_error *err)
{
    const struct cue_gap *gap = c->gaps, *end = c->gaps + c->gap_count;
    madrip_status st = MADRIP_OK;
    for (int i = 0; i < c->file_count && st == MADRIP_OK; i++) {
        struct cue_file *f = &c->files[i];
        uint64_t base = (uint64_t)f->base * MADRIP_FRAMES_PER_SECTOR;
        if (base > *pos)
            st = feed_silence(sink, opaque, base - *pos, err);
        struct placed p = {gap, gap, 0, sink, opaque};
        while (p.end < end && p.end->file == i)
            p.end++;
        gap = p.end;
        if (st != MADRIP_OK)
            break;
        if (f->kind == FILE_SKIP) {
            *pos += f->frames + (uint64_t)f->inner * MADRIP_FRAMES_PER_SECTOR;
            continue;
        }
        st = ripfiles_read_file(f, placed_feed, &p, err);
        /* A file that ends where the silence begins, or before. */
        for (; p.gap < p.end && st == MADRIP_OK; p.gap++)
            st = feed_silence(
                sink, opaque,
                (uint64_t)p.gap->length * MADRIP_FRAMES_PER_SECTOR, err);
    }
    uint64_t all = (uint64_t)c->end * MADRIP_FRAMES_PER_SECTOR;
    if (st == MADRIP_OK && c->tail && *pos < all)
        st = feed_silence(sink, opaque, all - *pos, err);
    return st;
}

bool ripfiles_frame_in(const struct cue *c, int file, uint64_t frame,
                       uint64_t *in_file)
{
    const struct cue_file *f = &c->files[file];
    uint64_t base = (uint64_t)f->base * MADRIP_FRAMES_PER_SECTOR;
    if (frame < base)
        return false;
    frame -= base;
    for (int i = 0; i < c->gap_count; i++) {
        const struct cue_gap *g = &c->gaps[i];
        if (g->file != file)
            continue;
        uint64_t at = (uint64_t)g->at * MADRIP_FRAMES_PER_SECTOR;
        uint64_t length = (uint64_t)g->length * MADRIP_FRAMES_PER_SECTOR;
        if (frame < at)
            break;
        if (frame - at < length)
            return false;
        frame -= length;
    }
    *in_file = frame;
    return frame < f->frames;
}

/* ------------------------------------------------------------------ */
/* The rip                                                             */
/* ------------------------------------------------------------------ */

/* The audio track numbered @n in @toc, its position among the audio
 * tracks (from 1) in *nth. */
const madrip_track *ripfiles_audio_track(const madrip_toc *toc, int n, int *nth)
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

/* Whether the data tracks no file holds (REM DATA TRACK) fit the tracks
 * the sheet has, whose files end at @end on the disc: one after another
 * right before them, *before of them, or after them.  If so *shift is how
 * much later on the disc the files are for the ones before: 0 when a
 * PREGAP stands for those.  A sheet edited since may have them wrong. */
static bool data_fits(const struct cue *c, int32_t end, int *before,
                      int32_t *shift)
{
    int first = c->tracks[0].number;
    int32_t at = c->files[c->tracks[0].file1].base + c->tracks[0].index1;
    int i = 0;
    *shift = 0;
    for (; i < c->data_count && c->data[i].number < first; i++)
        if (i &&
            (c->data[i].number != c->data[i - 1].number + 1 ||
             c->data[i].start != c->data[i - 1].start + c->data[i - 1].length))
            return false;
    *before = i;
    if (i) {
        const struct cue_data *d = &c->data[i - 1];
        *shift = d->start + d->length - at;
        if (d->number != first - 1 || *shift < 0 ||
            (*shift && c->tracks[0].silence) ||
            *shift > MADRIP_MAX_SECTORS - end)
            return false;
        end += *shift;
    }
    int next = c->tracks[c->track_count - 1].number + 1;
    for (; i < c->data_count; i++, next++) {
        const struct cue_data *d = &c->data[i];
        /* In the same session, or after the gap before another. */
        if (d->number != next ||
            (d->start != end && d->start - end < MADRIP_SESSION_GAP))
            return false;
        end = d->start + d->length;
    }
    return true;
}

/* A data track no file holds, added to @toc. */
static bool add_data(madrip_toc *toc, const struct cue_data *d, int session)
{
    if (!toc_add(toc, d->number, d->start, d->length, false, d->start))
        return false;
    toc->tracks[toc->track_count - 1].session = session;
    if (session > toc->session_count)
        toc->session_count = session;
    toc->leadout = d->start + d->length;
    return true;
}

/* The disc's TOC from the cue sheet @path alone: its tracks where it has
 * them, and the data tracks it says no file holds; the lead-out at its
 * end.  *sessions is whether it says which sessions they are in. */
static madrip_status toc_from_cue(const char *path, const struct cue *c,
                                  madrip_toc *toc, bool *sessions,
                                  madrip_error *err)
{
    memset(toc, 0, sizeof(*toc));
    int32_t gaps = 0, shift = 0;
    int before = 0;
    for (int i = 1; i < c->track_count; i++)
        if (c->tracks[i].session > c->tracks[i - 1].session)
            gaps += MADRIP_SESSION_GAP;
    bool data = c->data_count && data_fits(c, c->end + gaps, &before, &shift);
    if (!data)
        before = shift = 0;
    *sessions = c->session || data;
    for (int i = 0; i < before; i++)
        if (!add_data(toc, &c->data[i], 1))
            return madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_CUE_BAD,
                               N_("%s: not a cue sheet madrip can read"), path);
    /* A later session (REM SESSION) begins on the disc after the gap
     * between them, which its files leave out: there, as the drive's
     * TOC has it, so that the disc's IDs are the disc's. */
    int32_t gap = shift;
    for (int i = 0; i < c->track_count; i++) {
        const struct cue_track *t = &c->tracks[i];
        if (i && t->session > c->tracks[i - 1].session)
            gap += MADRIP_SESSION_GAP;
        int32_t start = c->files[t->file1].base + t->index1;
        int32_t next = i + 1 < c->track_count
                           ? c->files[c->tracks[i + 1].file1].base +
                                 c->tracks[i + 1].index1
                           : c->end;
        int32_t pregap =
            (t->file0 >= 0 ? c->files[t->file0].base + t->index0 : start) -
            t->silence;
        /* A PREGAP for the data tracks before it is not its pregap. */
        if (!i && before && pregap + gap < toc->leadout)
            pregap = toc->leadout - gap;
        /* A file's indexes go forward: a track past the next one's start,
         * or the end, is past its file's end. */
        if (next < start)
            return madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_FILES_SHORT,
                               N_("the files end before track %d does"),
                               t->number);
        if (!toc_add(toc, t->number, start + gap, next - start, t->audio,
                     pregap + gap))
            return madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_CUE_BAD,
                               N_("%s: not a cue sheet madrip can read"), path);
        toc->tracks[toc->track_count - 1].session = t->session;
        if (t->session > toc->session_count)
            toc->session_count = t->session;
    }
    toc->leadout = c->end + gap;
    for (int i = before; data && i < c->data_count; i++) {
        int session = toc->tracks[toc->track_count - 1].session;
        session += c->data[i].start != toc->leadout;
        if (!add_data(toc, &c->data[i], session))
            return madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_CUE_BAD,
                               N_("%s: not a cue sheet madrip can read"), path);
    }
    return MADRIP_OK;
}

/* The lossless formats' (the last is some systems' FLAC's). */
static const char *const extensions[] = {"flac", "wv",  "m4a", "wav",
                                         "aiff", "aif", "FLAC"};

static bool is_there(const char *path)
{
    FILE *f = madrip_fopen(path, "rb");
    if (f)
        fclose(f);
    return f != NULL;
}

/* A cue sheet names the files as they were ripped, and another program
 * may have compressed them since: EAC's sheets say "01.wav" of what is
 * 01.flac.  Where @f's is not there, the file of its name in a lossless
 * format that is: what it is, is told from its content. */
static madrip_status find_compressed(const madrip_ctx *ctx, struct cue_file *f,
                                     madrip_error *err)
{
    if (f->has_data || is_there(f->path)) /* data is not compressed */
        return MADRIP_OK;
    const char *dot = strrchr(f->path, '.');
    if (!dot || strpbrk(dot, "/\\"))
        return MADRIP_OK;
    size_t stem = (size_t)(dot - f->path) + 1;
    for (size_t i = 0; i < sizeof(extensions) / sizeof(extensions[0]); i++) {
        char *path = malloc(stem + strlen(extensions[i]) + 1);
        if (!path)
            return madrip_fail_memory(err);
        memcpy(path, f->path, stem);
        strcpy(path + stem, extensions[i]);
        if (is_there(path)) {
            madrip_log(ctx, MADRIP_LOG_DEBUG, "%s: read from %s", f->path,
                       path);
            free(f->path);
            f->path = path;
            break;
        }
        free(path);
    }
    return MADRIP_OK;
}

/* A directory's files of one extension, by name. */
#define LISTING_MAX (4 * (MADRIP_MAX_TRACKS + 1))
struct listing {
    const char *extension;
    char *names[LISTING_MAX];
    int count;
    bool more, failed; /* than there is room for; memory ran out */
};

static bool same_letters(const char *a, const char *b)
{
    for (; *a && *b; a++, b++)
        if (madrip_ascii_tolower((unsigned char)*a) !=
            madrip_ascii_tolower((unsigned char)*b))
            return false;
    return *a == *b;
}

static void list_file(void *opaque, const char *name)
{
    struct listing *l = opaque;
    const char *dot = strrchr(name, '.');
    /* ".x" is hidden, and "._x" macOS's, of x. */
    if (name[0] == '.' || !dot || !same_letters(dot + 1, l->extension))
        return;
    if (l->count == LISTING_MAX)
        l->more = true;
    else if ((l->names[l->count] = madrip_strdup(name)))
        l->count++;
    else
        l->failed = true;
}

/* How much of the start of all @count @names is the same, but not into a
 * number: "01" and "02" both begin with a 0. */
static size_t same_start(char *const *names, int count)
{
    size_t same = strlen(names[0]);
    for (int i = 1; i < count; i++) {
        size_t n = 0;
        while (n < same && names[i][n] == names[0][n])
            n++;
        same = n;
    }
    while (same && isdigit((unsigned char)names[0][same - 1]))
        same--;
    return same;
}

/* The number, of three digits at most, that *p begins with, passed over;
 * -1 if none. */
static int leading_number(const char **p)
{
    int n = 0, digits = 0;
    for (; isdigit((unsigned char)**p) && digits < 4; (*p)++, digits++)
        n = n * 10 + (**p - '0');
    return digits && digits < 4 ? n : -1;
}

/* @names in the order of the numbers they begin with, after what is the
 * same in all ("Artist - ", a disc's "1-"): one after another, from any
 * (a second disc's may go on from the first's).  False if they are not. */
static bool order_names(char **names, int count)
{
    char *ordered[LISTING_MAX] = {0};
    size_t same = same_start(names, count);
    int first = -1;
    for (int i = 0; i < count; i++) {
        const char *p = names[i] + same;
        int n = leading_number(&p);
        if (n < 0)
            return false;
        if (first < 0 || n < first)
            first = n;
    }
    for (int i = 0; i < count; i++) {
        const char *p = names[i] + same;
        int at = leading_number(&p) - first;
        if (at >= count || ordered[at])
            return false;
        ordered[at] = names[i];
    }
    memcpy(names, ordered, (size_t)count * sizeof(*names));
    return true;
}

/* Those of @l's of disc @disc, "1-01" or "1.01" of the first, where the
 * files of several are together: to @names; how many. */
static int names_of_disc(const struct listing *l, int disc, char **names)
{
    size_t same = l->count ? same_start(l->names, l->count) : 0;
    int count = 0;
    for (int i = 0; i < l->count; i++) {
        const char *p = l->names[i] + same;
        if (leading_number(&p) != disc)
            continue;
        const char *rest = p;
        while (*p && strchr(" .-_", *p))
            p++;
        if (p > rest && isdigit((unsigned char)*p))
            names[count++] = l->names[i];
    }
    return count;
}

/* The disc a cue sheet's name says it is of, "(Disc 1)", "CD2"; or 0. */
static int disc_in_name(const char *cue)
{
    const char *base = cue;
    for (const char *p = cue; *p; p++)
        if (*p == '/' || *p == '\\')
            base = p + 1;
    for (const char *p = base; *p; p++) {
        if (p > base && isalpha((unsigned char)p[-1]))
            continue;
        const char *q = starts_nocase(p, "disc") || starts_nocase(p, "disk")
                            ? p + 4
                        : starts_nocase(p, "cd") ? p + 2
                                                 : NULL;
        if (!q)
            continue;
        while (*q == ' ' || *q == '-' || *q == '_')
            q++;
        int n = leading_number(&q);
        if (n > 0 && n < 100)
            return n;
    }
    return 0;
}

/* The track file @i holds the start of, if it is one alone; else 0. */
static int track_of(const struct cue *c, int i)
{
    int number = 0;
    for (int t = 0; t < c->track_count; t++)
        if (c->tracks[t].file1 == i) {
            if (number)
                return 0;
            number = c->tracks[t].number;
        }
    return number;
}

/* Where files of the cue sheet @cue's are not there by any extension:
 * renamed since, or their names not in the sheet's encoding.  Those of
 * one format beside it (or of the sheet's disc, if there are several's),
 * if they are as many as it names, are taken by their track numbers, or
 * a disc's one file as it is.  A wrong guess does
 * not pass for the rip: the databases are asked of its audio.
 * *@matched, how many. */
static madrip_status find_renamed(const madrip_ctx *ctx, const char *cue,
                                  struct cue *c, int *matched,
                                  madrip_error *err)
{
    bool missing = false;
    for (int i = 0; i < c->file_count; i++) {
        if (c->files[i].has_data)
            return MADRIP_OK;
        missing |= !is_there(c->files[i].path);
    }
    if (!missing)
        return MADRIP_OK;
    char *dir = beside(cue, ".");
    if (!dir)
        return madrip_fail_memory(err);
    madrip_status st = MADRIP_OK;
    bool done = false;
    for (size_t e = 0; !done && st == MADRIP_OK &&
                       e < sizeof(extensions) / sizeof(extensions[0]);
         e++) {
        struct listing l = {.extension = extensions[e]};
        char *paths[MADRIP_MAX_TRACKS + 1] = {0};
        madrip_dir_each(dir, list_file, &l);
        char *names[LISTING_MAX];
        int count = l.count;
        memcpy(names, l.names, sizeof(names));
        if (count > c->file_count) {
            const int disc = c->disc ? c->disc : disc_in_name(cue);
            count = disc ? names_of_disc(&l, disc, names) : 0;
        }
        bool ok = !l.more && !l.failed && count == c->file_count &&
                  (count == 1 || order_names(names, count));
        for (int i = 0; ok && i < c->file_count; i++) {
            int number = track_of(c, i);
            int at = count == 1 ? 0 : number - c->tracks[0].number;
            ok = (count == 1 || number) && at < count &&
                 (paths[i] = beside(cue, names[at])) != NULL;
        }
        /* Those there by their names are the same ones by number. */
        for (int i = 0; ok && i < c->file_count; i++)
            ok = !is_there(c->files[i].path) ||
                 strcmp(c->files[i].path, paths[i]) == 0;
        for (int i = 0; ok && i < c->file_count; i++) {
            if (strcmp(c->files[i].path, paths[i]) == 0)
                continue;
            madrip_log(ctx, MADRIP_LOG_DEBUG, "%s: read from %s",
                       c->files[i].path, paths[i]);
            free(c->files[i].path);
            c->files[i].path = paths[i];
            paths[i] = NULL;
            (*matched)++;
        }
        done = ok;
        if (l.failed)
            st = madrip_fail_memory(err);
        for (int i = 0; i < c->file_count; i++)
            free(paths[i]);
        for (int i = 0; i < l.count; i++)
            free(l.names[i]);
    }
    free(dir);
    return st;
}

madrip_status ripfiles_load(const madrip_ctx *ctx, const char *cue,
                            const char *log_path, bool find_log,
                            struct ripfiles *rf, madrip_error *err)
{
    memset(rf, 0, sizeof(*rf));
    rf->log_check = MADRIP_RIP_LOG_CHECK_UNSIGNED;
    struct cue *c = calloc(1, sizeof(*c));
    madrip_rip_log *parsed = calloc(1, sizeof(*parsed));
    char *text = NULL;
    size_t size;
    madrip_status st = MADRIP_OK;
    rf->cue = c;
    if (!c || !parsed) {
        free(parsed);
        parsed = NULL;
        st = madrip_fail_memory(err);
        goto fail;
    }

    /* The log: the one given, or the one beside the cue sheet. */
    if (log_path) {
        rf->log_path = madrip_strdup(log_path);
    } else if (find_log) {
        size_t n = strlen(cue);
        if (n > 4 &&
            (strcmp(cue + n - 4, ".cue") == 0 ||
             strcmp(cue + n - 4, ".CUE") == 0) &&
            (rf->log_path = malloc(n + 1))) {
            memcpy(rf->log_path, cue, n - 4);
            memcpy(rf->log_path + n - 4, ".log", 5);
            FILE *f = madrip_fopen(rf->log_path, "rb");
            if (f)
                fclose(f);
            else {
                free(rf->log_path);
                rf->log_path = NULL;
            }
        }
    }
    if (!rf->log_path) {
        free(parsed);
        parsed = NULL;
    } else {
        if ((st = ripfiles_read_whole(rf->log_path, &text, &size, err)) !=
            MADRIP_OK)
            goto fail;
        st = madrip_log_parse_into(text, size, parsed, err);
        if (st == MADRIP_OK)
            madrip_rip_log_verify(text, size, &rf->log_check, NULL);
        free(text);
        text = NULL;
        if (st == MADRIP_ERR_PARSE && !log_path) {
            /* Found, not given: another ripper's (EAC's, cyanrip's),
             * which the cue sheet does without. */
            rf->foreign_log = true;
            free(rf->log_path);
            rf->log_path = NULL;
            free(parsed);
            parsed = NULL;
            st = MADRIP_OK;
            madrip_clear_error(err);
        } else if (st != MADRIP_OK) {
            madrip_error e;
            madrip_clear_error(&e);
            if (err)
                madrip_error_forward(&e, err);
            madrip_wrap(err, &e, "%s", rf->log_path);
            goto fail;
        }
    }

    /* The cue sheet, and how long each of its files is. */
    if ((st = ripfiles_read_whole(cue, &text, &size, err)) != MADRIP_OK)
        goto fail;
    char *utf8 = ripfiles_from_utf16(text, size);
    if (utf8) {
        free(text);
        text = utf8;
    }
    if ((st = cue_parse(cue, text, c, err)) != MADRIP_OK)
        goto fail;
    for (int i = 0; i < c->file_count; i++)
        if ((st = find_compressed(ctx, &c->files[i], err)) != MADRIP_OK)
            goto fail;
    if ((st = find_renamed(ctx, cue, c, &rf->renamed, err)) != MADRIP_OK)
        goto fail;
    int32_t pos = 0;
    for (int i = 0; i < c->file_count; i++) {
        struct cue_file *f = &c->files[i];
        if ((st = file_probe(ctx, f, err)) != MADRIP_OK)
            goto fail;
        /* What a file says of its length is not believed past a disc's. */
        uint64_t sectors = f->frames / MADRIP_FRAMES_PER_SECTOR +
                           (f->frames % MADRIP_FRAMES_PER_SECTOR != 0);
        if (f->lead > MADRIP_MAX_SECTORS - pos ||
            sectors > (uint64_t)(MADRIP_MAX_SECTORS - pos - f->lead) ||
            f->inner > MADRIP_MAX_SECTORS - pos - f->lead - (int32_t)sectors) {
            st = madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_CUE_BAD,
                             N_("%s: not a cue sheet madrip can read"), cue);
            goto fail;
        }
        f->base = pos + f->lead;
        pos = f->base + (int32_t)sectors + f->inner;
    }
    if (c->tail > MADRIP_MAX_SECTORS - pos) {
        st = madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_CUE_BAD,
                         N_("%s: not a cue sheet madrip can read"), cue);
        goto fail;
    }
    c->end = pos + c->tail;

    /* The disc's TOC: the log's, where the cue sheet's tracks begin
     * where it says (all moved alike, if the files start later). */
    int32_t shift = 0;
    bool sessions = false;
    if (parsed && parsed->has_toc) {
        rf->toc = parsed->toc;
        rf->toc_from_log = true;
        bool first = true;
        for (int i = 0; i < c->track_count; i++) {
            const struct cue_track *t = &c->tracks[i];
            int32_t at = c->files[t->file1].base + t->index1;
            int nth;
            const madrip_track *k =
                ripfiles_audio_track(&rf->toc, t->number, &nth);
            if (!t->audio)
                continue;
            if (!k) {
                st = madrip_fail(
                    err, MADRIP_ERR_PARSE, MADRIP_E_LOG_CUE,
                    N_("the cue sheet and the log do not agree on track %d"),
                    t->number);
                goto fail;
            }
            if (first)
                shift = k->start - at;
            first = false;
            if (k->start != at + shift) {
                st = madrip_fail(
                    err, MADRIP_ERR_PARSE, MADRIP_E_LOG_CUE,
                    N_("the cue sheet and the log do not agree on track %d"),
                    t->number);
                goto fail;
            }
        }
    } else if ((st = toc_from_cue(cue, c, &rf->toc, &sessions, err)) !=
               MADRIP_OK) {
        goto fail;
    }
    rf->toc.size = sizeof(rf->toc);
    /* The cue sheet's sessions, if it says; else as the tracks are. */
    if (!sessions)
        madrip_toc_guess_sessions(&rf->toc);
    rf->log = parsed;
    rf->cue_text = text; /* the cue sheet's, kept as long as it is */
    madrip_clear_error(err);
    return MADRIP_OK;

fail:
    free(text);
    free(parsed);
    ripfiles_free(rf);
    return st;
}

void ripfiles_free(struct ripfiles *rf)
{
    if (!rf)
        return;
    if (rf->cue)
        ripfiles_cue_free(rf->cue);
    free(rf->cue);
    free(rf->log);
    free(rf->log_path);
    free(rf->cue_text);
    memset(rf, 0, sizeof(*rf));
}
