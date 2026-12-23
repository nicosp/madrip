/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Repairing a finished rip from the CTDB (ctdbfix.c decodes): its files
 * read as madrip verify reads them (ripfiles.c), the whole disc's audio
 * from the first audio track's INDEX 01 to the audio's end, once to find
 * what to fix, and once more, as written, to check that the rip in the
 * new directory is the entry's.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef MADRIP_HAVE_FLAC
#include <FLAC/metadata.h>
#include <FLAC/stream_encoder.h>
#endif

#include "compat.h"
#include "ctdbfix.h"
#include "internal.h"
#include "ripfiles.h"
#include "encoder.h"
#include "mp4tags.h"
#ifdef MADRIP_HAVE_WAVPACK
#include "wvpack.h"
#endif

#include <madrip/ctdb.h>
#include <madrip/repair.h>
#include <madrip/template.h>

#include "ctdb_private.h"
#include <madrip/core.h>

void madrip_repair_options_init_sized(madrip_repair_options *o, size_t size)
{
    if (!o || size < sizeof(o->size))
        return;
    memset(o, 0, size);
    o->size = size;
    MADRIP_SET_DEFAULT(o, find_log, true);
}

/* The first version's fields, 0.1's. */
#define REPAIR_OPTIONS_FIRST                                                   \
    MADRIP_FIELD_END(madrip_repair_options, progress_data)

/* The report, and its tracks, which madrip_repair_track_at() hands out. */
struct report {
    madrip_repair_report pub; /* first: a report is its storage */
    madrip_repair_track tracks[MADRIP_MAX_TRACKS];
    madrip_toc toc; /* what pub.toc points to */
    char **written; /* what pub.written points to */
};
#define OWN(r) ((struct report *)(r))

const madrip_repair_track *madrip_repair_track_at(const madrip_repair_report *r,
                                                  size_t index)
{
    return r && index < r->track_count
               ? &((const struct report *)r)->tracks[index]
               : NULL;
}

void madrip_repair_report_free(madrip_repair_report *r)
{
    if (!r)
        return;
    madrip_free_const(r->log_path);
    for (size_t i = 0; i < r->written_count; i++)
        free(OWN(r)->written[i]);
    free(OWN(r)->written);
    free(r);
}

/* The stretch of the timeline the disc's audio is, in frames. */
struct disc {
    uint64_t from, to;
    /* Each audio track's [from, to), in frames on the timeline. */
    struct {
        int number;
        uint64_t from, to;
    } tracks[MADRIP_MAX_TRACKS];
    int count;
};

/* Every file read in timeline order, the frames in [d->from, d->to) to
 * @sink (silence where no file is), with progress. */
struct walk {
    const madrip_repair_options *o;
    uint64_t pos;               /* the timeline's frame */
    uint64_t from, to;
    uint64_t done, total;       /* for progress */
    void (*sink)(void *opaque, uint64_t frame, const int16_t *samples,
                 size_t frames);
    void *opaque;
};

static madrip_status walk_feed(void *opaque, const int16_t *samples,
                               size_t frames, madrip_error *err)
{
    struct walk *w = opaque;
    if (w->o->cancel && w->o->cancel(w->o->cancel_data))
        return madrip_fail_cancelled(err);
    uint64_t a = w->pos > w->from ? w->pos : w->from;
    uint64_t b = w->pos + frames < w->to ? w->pos + frames : w->to;
    if (a < b)
        w->sink(w->opaque, a, samples + 2 * (a - w->pos), (size_t)(b - a));
    w->pos += frames;
    w->done += frames;
    madrip_frames_progress(w->o->progress, w->o->progress_data, w->done,
                           w->total);
    return MADRIP_OK;
}

static madrip_status walk_files(struct ripfiles *rf, struct walk *w,
                                madrip_error *err)
{
    static const int16_t zeros[2 * 1024] = {0};
    struct cue *c = rf->cue;
    w->pos = 0;
    madrip_status st = MADRIP_OK;
    for (int i = 0; i < c->file_count && st == MADRIP_OK; i++) {
        struct cue_file *f = &c->files[i];
        uint64_t base = (uint64_t)f->base * MADRIP_FRAMES_PER_SECTOR;
        while (w->pos < base && st == MADRIP_OK) {
            uint64_t left = base - w->pos;
            size_t n = left < 1024 ? (size_t)left : 1024;
            st = walk_feed(w, zeros, n, err);
        }
        if (st != MADRIP_OK)
            break;
        if (f->kind == FILE_SKIP)
            w->pos += f->frames;
        else
            st = ripfiles_read_file(f, walk_feed, w, err);
    }
    return st;
}

/* Pass 1: the whole disc into ctdbfix. */
static void into_fix(void *opaque, uint64_t frame, const int16_t *samples,
                     size_t frames)
{
    (void)frame;
    ctdbfix_feed(opaque, samples, frames);
}

/* Pass 3: the CRC of the written rip's window, entry-aligned. */
struct check {
    uint64_t from_word, to_word;   /* from the disc's audio's start */
    uint64_t disc_from;            /* the timeline frame it starts at */
    uint32_t crc;
};

static void into_check(void *opaque, uint64_t frame, const int16_t *samples,
                       size_t frames)
{
    struct check *k = opaque;
    uint64_t w = (frame - k->disc_from) * 2;
    unsigned char b[2 * 2 * 512];
    size_t nb = 0;
    for (size_t i = 0; i < frames * 2; i++, w++) {
        if (w < k->from_word || w >= k->to_word)
            continue;
        unsigned v = (uint16_t)samples[i];
        b[nb++] = (unsigned char)v;
        b[nb++] = (unsigned char)(v >> 8);
        if (nb == sizeof(b)) {
            k->crc = madrip_crc32(k->crc, b, nb);
            nb = 0;
        }
    }
    if (nb)
        k->crc = madrip_crc32(k->crc, b, nb);
}

/* The disc's audio on the timeline: from the first audio track's INDEX
 * 01 to the audio's end, every audio track in the cue sheet. */
static bool find_disc(const struct ripfiles *rf, struct disc *d,
                      madrip_error *why)
{
    const madrip_toc *toc = &rf->toc;
    const struct cue *c = rf->cue;
    memset(d, 0, sizeof(*d));
    int32_t first = -1, end = -1;
    for (int i = 0; i < toc->track_count; i++)
        if (toc->tracks[i].audio) {
            if (first < 0)
                first = toc->tracks[i].start;
            end = toc->tracks[i].start + toc->tracks[i].length;
        }
    if (first < 0) {
        madrip_fail(why, MADRIP_ERR_NOT_AUDIO, MADRIP_E_NO_AUDIO,
                    N_("no audio tracks"));
        return false;
    }
    bool have_first = false;
    int32_t shift = 0;
    for (int i = 0; i < toc->track_count; i++) {
        const madrip_track *k = &toc->tracks[i];
        if (!k->audio)
            continue;
        const struct cue_track *t = NULL;
        for (int j = 0; j < c->track_count && !t; j++)
            if (c->tracks[j].number == k->number && c->tracks[j].audio)
                t = &c->tracks[j];
        if (!t) {
            madrip_fail(why, MADRIP_ERR_UNSUPPORTED, MADRIP_E_REPAIR_WHOLE,
                        N_("track %d is not in the cue sheet: repair needs "
                           "the whole disc's audio"),
                        k->number);
            return false;
        }
        int32_t at = c->files[t->file1].base + t->index1;
        if (!have_first)
            shift = k->start - at;
        have_first = true;
        if (k->start != at + shift) {
            madrip_fail(why, MADRIP_ERR_UNSUPPORTED, MADRIP_E_REPAIR_PLACE,
                        N_("track %d is not where the disc has it"), k->number);
            return false;
        }
        if (rf->log && rf->log->tracks[k->number].deemphasized) {
            madrip_fail(why, MADRIP_ERR_UNSUPPORTED, MADRIP_E_REPAIR_DEEMPHASIS,
                        N_("track %d was written de-emphasised: its audio is "
                           "not the disc's"),
                        k->number);
            return false;
        }
        d->tracks[d->count].number = k->number;
        d->tracks[d->count].from = (uint64_t)at * MADRIP_FRAMES_PER_SECTOR;
        d->tracks[d->count++].to =
            (uint64_t)(at + k->length) * MADRIP_FRAMES_PER_SECTOR;
    }
    d->from = (uint64_t)(first - shift) * MADRIP_FRAMES_PER_SECTOR;
    d->to = (uint64_t)(end - shift) * MADRIP_FRAMES_PER_SECTOR;
    if (end - shift > c->end) {
        madrip_fail(why, MADRIP_ERR_UNSUPPORTED, MADRIP_E_AUDIO_SHORT,
                    N_("the files end before the disc's audio does"));
        return false;
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* Writing the repaired rip                                            */
/* ------------------------------------------------------------------ */

static bool is_separator(char c)
{
#ifdef _WIN32
    return c == '/' || c == '\\';
#else
    return c == '/';
#endif
}

static char *join(const char *dir, const char *name)
{
    size_t a = strlen(dir), b = strlen(name);
    char *s = malloc(a + b + 2);
    if (!s)
        return NULL;
    memcpy(s, dir, a);
    size_t n = a;
    if (a && !is_separator(dir[a - 1]))
        s[n++] = '/';
    memcpy(s + n, name, b + 1);
    return s;
}

/* @path's name relative to the cue sheet's directory, or its last part. */
static const char *relative(const char *cue, const char *path)
{
    size_t dir = strlen(cue);
    while (dir && !is_separator(cue[dir - 1]))
        dir--;
    if (dir && strncmp(path, cue, dir) == 0 && path[dir])
        return path + dir;
    const char *base = path;
    for (const char *p = path; *p; p++)
        if (is_separator(*p))
            base = p + 1;
    return base;
}

/* Whether @name, relative(), stays in the directory it is put in: no part
 * of it is "..", and on Windows none names a drive or a file's stream. */
static bool stays_in(const char *name)
{
    for (const char *p = name; *p;) {
        size_t n = 0;
        while (p[n] && !is_separator(p[n])) {
#ifdef _WIN32
            if (p[n] == ':')
                return false;
#endif
            n++;
        }
        size_t dots = 0;
        while (dots < n && p[dots] == '.')
            dots++;
        size_t rest = dots;
#ifdef _WIN32
        /* Windows takes dots and spaces off a name's end. */
        while (rest < n && (p[rest] == ' ' || p[rest] == '.'))
            rest++;
#endif
        if (dots >= 2 && rest == n)
            return false;
        p += n;
        while (is_separator(*p))
            p++;
    }
    return true;
}

static bool exists(const char *path)
{
    FILE *f = madrip_fopen(path, "rb");
    if (f)
        fclose(f);
    return f != NULL;
}

static madrip_status copy_file(const char *from, const char *to,
                               madrip_error *err)
{
    FILE *in = madrip_fopen(from, "rb");
    if (!in)
        return madrip_fail_file(err, MADRIP_ERR_OPEN, MADRIP_E_FILE_OPEN,
                                N_("%s: cannot open"), from);
    FILE *out = madrip_fopen(to, "wb");
    if (!out) {
        madrip_status st =
            madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_CREATE,
                             N_("%s: cannot create"), to);
        fclose(in);
        return st;
    }
    unsigned char buf[65536];
    size_t n;
    bool written = true;
    while (written && (n = fread(buf, 1, sizeof(buf), in)) > 0)
        written = fwrite(buf, 1, n, out) == n;
    bool read = !ferror(in);
    fclose(in);
    if (fclose(out) != 0)
        written = false;
    if (!read)
        return madrip_fail(err, MADRIP_ERR_READ, MADRIP_E_FILE_READ,
                           N_("%s: cannot read"), from);
    return written
               ? MADRIP_OK
               : madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                                  N_("%s: cannot write"), to);
}

/* The fixes in [@from, @to) of the disc's words: their range in @fixes. */
static void fixes_in(const ctdbfix_fix *fixes, size_t count, uint64_t from,
                     uint64_t to, size_t *a, size_t *b)
{
    size_t i = 0;
    while (i < count && fixes[i].word < from)
        i++;
    *a = i;
    while (i < count && fixes[i].word < to)
        i++;
    *b = i;
}

/* WAV or raw: the copy, its samples changed in place. */
static madrip_status patch_file(const struct cue_file *cf, const char *path,
                                const ctdbfix_fix *fixes, size_t count,
                                int64_t first_word, madrip_error *err)
{
    FILE *f = madrip_fopen(path, "r+b");
    if (!f)
        return madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_OPEN,
                                N_("%s: cannot open"), path);
    bool ok = true;
    for (size_t i = 0; i < count && ok; i++) {
        uint64_t at = cf->data_offset +
                      2 * (uint64_t)((int64_t)fixes[i].word - first_word);
        unsigned char b[2];
        ok = madrip_fseek64(f, (int64_t)at, SEEK_SET) == 0 &&
             fread(b, 1, 2, f) == 2;
        unsigned m = fixes[i].mask;
        if (cf->kind == FILE_RAW_BE) {
            b[0] ^= (unsigned char)(m >> 8);
            b[1] ^= (unsigned char)m;
        } else {
            b[0] ^= (unsigned char)m;
            b[1] ^= (unsigned char)(m >> 8);
        }
        ok = ok && madrip_fseek64(f, (int64_t)at, SEEK_SET) == 0 &&
             fwrite(b, 1, 2, f) == 2;
    }
    if (fclose(f) != 0)
        ok = false;
    return ok ? MADRIP_OK
              : madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                                 N_("%s: cannot write"), path);
}

/* Where a file being encoded again is in its fixes. */
struct fix_cursor {
    const ctdbfix_fix *fixes;
    size_t count, next;
    /* The next sample's, on the disc: negative before track 1's INDEX 01,
     * where no fix is. */
    int64_t word;
};

/* The next sample, @sample, fixed. */
static int16_t fix_sample(struct fix_cursor *c, int16_t sample)
{
    unsigned v = (uint16_t)sample;
    while (c->next < c->count && (int64_t)c->fixes[c->next].word < c->word)
        c->next++;
    if (c->next < c->count && (int64_t)c->fixes[c->next].word == c->word)
        v ^= c->fixes[c->next++].mask;
    c->word++;
    return (int16_t)(v >= 0x8000 ? (int)v - 0x10000 : (int)v);
}

#ifdef MADRIP_HAVE_FLAC
struct reencode {
    const madrip_repair_options *o;
    FLAC__StreamEncoder *enc;
    struct fix_cursor at;
    FLAC__int32 buf[2 * 4096];
    bool failed;
};

static madrip_status reencode_feed(void *opaque, const int16_t *samples,
                                   size_t frames, madrip_error *err)
{
    struct reencode *r = opaque;
    if (r->o->cancel && r->o->cancel(r->o->cancel_data))
        return madrip_fail_cancelled(err);
    while (frames && !r->failed) {
        size_t n = frames < 4096 ? frames : 4096;
        for (size_t i = 0; i < 2 * n; i++)
            r->buf[i] = fix_sample(&r->at, samples[i]);
        if (!FLAC__stream_encoder_process_interleaved(r->enc, r->buf,
                                                      (uint32_t)n))
            r->failed = true;
        samples += 2 * n;
        frames -= n;
    }
    return r->failed ? madrip_fail(err, MADRIP_ERR_WRITE, MADRIP_E_ENCODE,
                                   N_("%s: cannot encode"), "flac")
                     : MADRIP_OK;
}

/* FLAC: decoded, fixed and encoded again, its metadata but the seek table
 * (which would point wrong) kept. */
static madrip_status reencode_flac(const madrip_repair_options *o,
                                   struct cue_file *cf, const char *path,
                                   const ctdbfix_fix *fixes, size_t count,
                                   int64_t first_word, madrip_error *err)
{
    FLAC__Metadata_Chain *chain = FLAC__metadata_chain_new();
    FLAC__StreamMetadata *blocks[64];
    unsigned nblocks = 0;
    if (!chain)
        return madrip_fail_memory(err);
    if (!FLAC__metadata_chain_read(chain, cf->path)) {
        FLAC__metadata_chain_delete(chain);
        return madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_FILE_READ,
                           N_("%s: cannot read"), cf->path);
    }
    FLAC__Metadata_Iterator *it = FLAC__metadata_iterator_new();
    if (it) {
        FLAC__metadata_iterator_init(it, chain);
        do {
            FLAC__StreamMetadata *m = FLAC__metadata_iterator_get_block(it);
            if (m->type == FLAC__METADATA_TYPE_STREAMINFO ||
                m->type == FLAC__METADATA_TYPE_SEEKTABLE || nblocks == 64)
                continue;
            FLAC__StreamMetadata *copy = FLAC__metadata_object_clone(m);
            if (copy)
                blocks[nblocks++] = copy;
        } while (FLAC__metadata_iterator_next(it));
        FLAC__metadata_iterator_delete(it);
    }
    FLAC__metadata_chain_delete(chain);

    madrip_status st = MADRIP_OK;
    struct reencode *r = calloc(1, sizeof(*r));
    FILE *out = r ? madrip_fopen(path, "w+b") : NULL;
    if (!r)
        st = madrip_fail_memory(err);
    else if (!out)
        st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_CREATE,
                              N_("%s: cannot create"), path);
    if (st == MADRIP_OK) {
        r->enc = FLAC__stream_encoder_new();
        r->o = o;
        r->at.fixes = fixes;
        r->at.count = count;
        r->at.word = first_word;
        FLAC__StreamEncoder *e = r->enc;
        if (!e || !FLAC__stream_encoder_set_channels(e, 2) ||
            !FLAC__stream_encoder_set_bits_per_sample(e, 16) ||
            !FLAC__stream_encoder_set_sample_rate(e, 44100) ||
            !FLAC__stream_encoder_set_compression_level(e, 8) ||
            !FLAC__stream_encoder_set_verify(e, true) ||
            !FLAC__stream_encoder_set_total_samples_estimate(e, cf->frames) ||
            (nblocks &&
             !FLAC__stream_encoder_set_metadata(e, blocks, nblocks)) ||
            FLAC__stream_encoder_init_FILE(e, out, NULL, NULL) !=
                FLAC__STREAM_ENCODER_INIT_STATUS_OK) {
            st = madrip_fail(err, MADRIP_ERR_WRITE, MADRIP_E_ENCODE,
                             N_("%s: cannot encode"), path);
            if (e)
                FLAC__stream_encoder_delete(e);
            r->enc = NULL;
            fclose(out); /* the encoder did not take it */
        }
        out = NULL;
    }
    if (st == MADRIP_OK) {
        st = ripfiles_read_file(cf, reencode_feed, r, err);
        bool finished = FLAC__stream_encoder_finish(r->enc); /* closes */
        if (r->failed || (st == MADRIP_OK && !finished))
            st = madrip_fail(err, MADRIP_ERR_WRITE, MADRIP_E_ENCODE,
                             N_("%s: cannot encode"), path);
        FLAC__stream_encoder_delete(r->enc);
    }
    if (out)
        fclose(out);
    for (unsigned i = 0; i < nblocks; i++)
        FLAC__metadata_object_delete(blocks[i]);
    free(r);
    return st;
}
#endif

struct reencode_any {
    const madrip_repair_options *o;
    const madrip_encoder *e;
    void *stream;
    struct fix_cursor at;
    int16_t buf[2 * 4096];
    madrip_error err; /* the encoder's, if it failed */
    bool failed;
};

static madrip_status reencode_any_feed(void *opaque, const int16_t *samples,
                                       size_t frames, madrip_error *err)
{
    struct reencode_any *r = opaque;
    if (r->o->cancel && r->o->cancel(r->o->cancel_data))
        return madrip_fail_cancelled(err);
    while (frames && !r->failed) {
        size_t n = frames < 4096 ? frames : 4096;
        for (size_t i = 0; i < 2 * n; i++)
            r->buf[i] = fix_sample(&r->at, samples[i]);
        r->failed = r->e->write(r->stream, r->buf, n, &r->err) != MADRIP_OK;
        samples += 2 * n;
        frames -= n;
    }
    return r->failed ? madrip_error_forward(err, &r->err) : MADRIP_OK;
}

/* The tags of the file at @from put into @to, written without any. */
typedef madrip_status (*copy_tags_fn)(const char *from, FILE *to,
                                      const char *to_path, madrip_error *err);

static madrip_status copy_mp4_tags(const char *from, FILE *to,
                                   const char *to_path, madrip_error *err)
{
    FILE *f = madrip_fopen(from, "rb");
    if (!f)
        return madrip_fail_file(err, MADRIP_ERR_OPEN, MADRIP_E_FILE_OPEN,
                                N_("%s: cannot open"), from);
    madrip_status st = madrip_mp4_copy_tags(f, from, to, to_path, err);
    fclose(f);
    return st;
}

/* A file decoded, fixed and encoded again by @e with @settings (NULL:
 * none), untagged; then its tags copied over as they were by @copy:
 * ALAC's (moov's meta, the cover in it) and WavPack's (its APEv2 tag). */
static madrip_status reencode_with(const madrip_repair_options *o,
                                   struct cue_file *cf, const char *path,
                                   const ctdbfix_fix *fixes, size_t count,
                                   int64_t first_word, const madrip_encoder *e,
                                   const void *settings, copy_tags_fn copy,
                                   madrip_error *err)
{
    madrip_status st = MADRIP_OK;
    struct reencode_any *r = calloc(1, sizeof(*r));
    void *stream = r ? calloc(1, e->stream_size) : NULL;
    FILE *out = stream ? madrip_fopen(path, "w+b") : NULL;
    if (!stream)
        st = madrip_fail_memory(err);
    else if (!out)
        st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_CREATE,
                              N_("%s: cannot create"), path);
    bool opened = false;
    if (st == MADRIP_OK) {
        r->o = o;
        r->e = e;
        r->stream = stream;
        r->at.fixes = fixes;
        r->at.count = count;
        r->at.word = first_word;
        st = e->open(stream, settings, out, NULL, NULL, cf->frames, err);
        opened = true;
    }
    if (st == MADRIP_OK) {
        st = ripfiles_read_file(cf, reencode_any_feed, r, err);
        if (r->failed)
            st = madrip_wrap(err, &r->err, "%s", path);
    }
    if (st == MADRIP_OK)
        st = e->finish(stream, err);
    if (opened && e->close)
        e->close(stream);
    if (st == MADRIP_OK)
        st = copy(cf->path, out, path, err);
    if (out && fclose(out) != 0 && st == MADRIP_OK)
        st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                              N_("%s: cannot write"), path);
    free(stream);
    free(r);
    return st;
}

/* A program's format (codec.h): written again by the context's encoder
 * of its decoder's name, with its options' defaults, and the tags its
 * decoder reads. */
struct reencode_program {
    const madrip_repair_options *o;
    madrip_writer *w;
    struct fix_cursor at;
    int16_t buf[2 * 4096];
};

static madrip_status reencode_program_feed(void *opaque, const int16_t *samples,
                                           size_t frames, madrip_error *err)
{
    struct reencode_program *r = opaque;
    if (r->o->cancel && r->o->cancel(r->o->cancel_data))
        return madrip_fail_cancelled(err);
    while (frames) {
        size_t n = frames < 4096 ? frames : 4096;
        for (size_t i = 0; i < 2 * n; i++)
            r->buf[i] = fix_sample(&r->at, samples[i]);
        madrip_status st = madrip_writer_feed(r->w, r->buf, n, err);
        if (st != MADRIP_OK)
            return st;
        samples += 2 * n;
        frames -= n;
    }
    return MADRIP_OK;
}

static madrip_status reencode_program(madrip_ctx *ctx,
                                      const madrip_repair_options *o,
                                      struct cue_file *cf, const char *path,
                                      const ctdbfix_fix *fixes, size_t count,
                                      int64_t first_word, madrip_error *err)
{
    const char *name = cf->decoder->info->name;
    madrip_error e;
    madrip_output *out = madrip_output_new(ctx, name, &e);
    if (!out)
        return madrip_fail(err, MADRIP_ERR_UNSUPPORTED, MADRIP_E_REPAIR_ENCODER,
                           N_("%s: no %s encoder to write it again with"), path,
                           name);
    madrip_tags *tags = madrip_tags_new(err);
    struct reencode_program *r = tags ? calloc(1, sizeof(*r)) : NULL;
    madrip_status st = MADRIP_OK;
    if (!r) {
        st = madrip_fail_memory(err);
        goto out;
    }
    if (cf->decoder->read_tags) {
        madrip_clear_error(err);
        st = cf->decoder->read_tags(cf->decoder->data, cf->path, tags, err);
        if (st != MADRIP_OK)
            goto out;
    }
    r->o = o;
    r->at.fixes = fixes;
    r->at.count = count;
    r->at.word = first_word;
    if (!(r->w = madrip_writer_open(1, &out, &path, tags, cf->frames, err))) {
        st = err ? err->status : MADRIP_ERR_WRITE;
        goto out;
    }
    madrip_writer_set_cancel(r->w, o->cancel, o->cancel_data);
    st = ripfiles_read_file(cf, reencode_program_feed, r, err);
    if (st == MADRIP_OK)
        st = madrip_writer_finish(r->w, err);
    else
        madrip_writer_abort(r->w);
out:
    free(r);
    madrip_tags_free(tags);
    madrip_output_free(out);
    return st;
}

#ifdef MADRIP_HAVE_WAVPACK
/* WavPack: encoded again as it was (fast, high...), its APEv2 tag, the
 * cover in it, copied byte for byte. */
static madrip_status reencode_wavpack(const madrip_repair_options *o,
                                      struct cue_file *cf, const char *path,
                                      const ctdbfix_fix *fixes, size_t count,
                                      int64_t first_word, madrip_error *err)
{
    const madrip_encoder *e = &madrip_encoder_wavpack;
    void *settings = calloc(1, e->settings_size);
    if (!settings)
        return madrip_fail_memory(err);
    e->init(settings);
    madrip_status st = madrip_wavpack_settings_of(cf->path, settings, err);
    if (st == MADRIP_OK)
        st = reencode_with(o, cf, path, fixes, count, first_word, e, settings,
                           madrip_wavpack_copy_tags, err);
    free(settings);
    return st;
}
#endif

/* ------------------------------------------------------------------ */
/* Repairing                                                           */
/* ------------------------------------------------------------------ */

/* An entry, and whether its TOC is the disc's (a fuzzy lookup gives
 * others). */
struct candidate {
    const ctdb_entry *e;
    bool same_toc;
};

/* The most entries a rip is held against, the likeliest: each takes
 * seconds. */
#define MAX_CANDIDATES 50

/* The disc's own TOC's entries first, then the most confident. */
static int by_confidence(const void *a, const void *b)
{
    const struct candidate *x = a, *y = b;
    if (x->same_toc != y->same_toc)
        return x->same_toc ? -1 : 1;
    return x->e->confidence > y->e->confidence   ? -1
           : x->e->confidence < y->e->confidence ? 1
                                                 : 0;
}

static bool add_written(madrip_repair_report *r, const char *path)
{
    char **grown =
        realloc(OWN(r)->written, (r->written_count + 1) * sizeof(*grown));
    if (!grown)
        return false;
    OWN(r)->written = grown;
    r->written = (const char *const *)grown;
    if (!(grown[r->written_count] = madrip_strdup(path)))
        return false;
    r->written_count++;
    return true;
}

static void remove_written(madrip_repair_report *r)
{
    for (size_t i = r->written_count; i-- > 0;) {
        madrip_remove(r->written[i]);
        free(OWN(r)->written[i]);
    }
    free(OWN(r)->written);
    OWN(r)->written = NULL;
    r->written = NULL;
    r->written_count = 0;
}

/* The repaired rip into o->out_dir, and read back: its CRC the entry's. */
static madrip_status write_rip(madrip_ctx *ctx, const madrip_repair_options *o,
                               struct ripfiles *rf, const struct disc *d,
                               const ctdbfix_fix *fixes, size_t count,
                               const ctdbfix *fix, int32_t offset,
                               uint32_t want_crc, madrip_repair_report *r,
                               madrip_error *err)
{
    struct cue *c = rf->cue;
    madrip_status st = MADRIP_OK;
    char *cue_out = join(o->out_dir, relative(o->cue, o->cue));
    if (!cue_out)
        return madrip_fail_memory(err);
    /* Nothing written over, and none twice. */
    for (int i = -1; i < c->file_count && st == MADRIP_OK; i++) {
        const char *name = relative(o->cue, i < 0 ? o->cue : c->files[i].path);
        /* The cue sheet names the files, and may be anyone's. */
        if (!stays_in(name)) {
            st = madrip_fail(err, MADRIP_ERR_UNSUPPORTED,
                             MADRIP_E_REPAIR_OUTSIDE,
                             N_("%s: outside the cue sheet's directory, so it "
                                "is not repaired"),
                             c->files[i].path);
            break;
        }
        bool twice = false;
        for (int j = -1; j < i && !twice; j++)
            twice =
                strcmp(name, relative(o->cue,
                                      j < 0 ? o->cue : c->files[j].path)) == 0;
        char *p = join(o->out_dir, name);
        if (!p)
            st = madrip_fail_memory(err);
        else if (twice || exists(p))
            st = madrip_fail(err, MADRIP_ERR_EXISTS, MADRIP_E_EXISTS,
                             N_("%s is there already: it is not written over"),
                             p);
        free(p);
    }
    if (st == MADRIP_OK &&
        ((st = madrip_path_make_parents(cue_out, err)) != MADRIP_OK ||
         (st = copy_file(o->cue, cue_out, err)) != MADRIP_OK ||
         !add_written(r, cue_out)))
        if (st == MADRIP_OK)
            st = madrip_fail_memory(err);
    free(cue_out);

    for (int i = 0; i < c->file_count && st == MADRIP_OK; i++) {
        struct cue_file *cf = &c->files[i];
        char *path = join(o->out_dir, relative(o->cue, cf->path));
        if (!path) {
            st = madrip_fail_memory(err);
            break;
        }
        /* Its frames' words, counted from the disc's audio's start. */
        uint64_t base = (uint64_t)cf->base * MADRIP_FRAMES_PER_SECTOR;
        int64_t first = 2 * ((int64_t)base - (int64_t)d->from);
        int64_t last = first + 2 * (int64_t)cf->frames;
        size_t a = 0, b = 0;
        if (cf->kind != FILE_SKIP && last > 0)
            fixes_in(fixes, count, first > 0 ? (uint64_t)first : 0,
                     (uint64_t)last, &a, &b);
        if ((st = madrip_path_make_parents(path, err)) != MADRIP_OK) {
            free(path);
            break;
        }
        if (a == b) {
            st = copy_file(cf->path, path, err);
        } else if (cf->kind == FILE_OTHER) {
            st = reencode_program(ctx, o, cf, path, fixes + a, b - a, first,
                                  err);
        } else if (cf->kind == FILE_ALAC) {
            st = reencode_with(o, cf, path, fixes + a, b - a, first,
                               &madrip_encoder_alac, NULL, copy_mp4_tags, err);
        } else if (cf->kind == FILE_WAVPACK) {
#ifdef MADRIP_HAVE_WAVPACK
            st = reencode_wavpack(o, cf, path, fixes + a, b - a, first, err);
#endif
        } else if (cf->kind == FILE_FLAC) {
#ifdef MADRIP_HAVE_FLAC
            st = reencode_flac(o, cf, path, fixes + a, b - a, first, err);
#endif
        } else {
            st = copy_file(cf->path, path, err);
            if (st == MADRIP_OK)
                st = patch_file(cf, path, fixes + a, b - a, first, err);
        }
        if (!add_written(r, path) && st == MADRIP_OK)
            st = madrip_fail_memory(err);
        free(path);
    }

    /* Read back: the entry's CRC, or it is all taken away again. */
    if (st == MADRIP_OK) {
        struct ripfiles out;
        char *cue = join(o->out_dir, relative(o->cue, o->cue));
        st = cue ? ripfiles_load(ctx, cue, NULL, false, &out, err)
                 : madrip_fail_memory(err);
        free(cue);
        if (st == MADRIP_OK) {
            uint64_t words = ctdbfix_words(fix);
            uint64_t laststride = CTDBFIX_STRIDE + words % CTDBFIX_STRIDE;
            struct check k = {
                (uint64_t)((int64_t)CTDBFIX_STRIDE - 2 * (int64_t)offset),
                (uint64_t)((int64_t)(words - laststride) - 2 * (int64_t)offset),
                d->from, 0};
            struct walk w = {o,
                             0,
                             d->from,
                             d->to,
                             d->to - d->from,
                             2 * (d->to - d->from),
                             into_check,
                             &k};
            st = walk_files(&out, &w, err);
            ripfiles_free(&out);
            if (st == MADRIP_OK && k.crc != want_crc)
                st = madrip_fail(err, MADRIP_ERR_WRITE, MADRIP_E_REPAIR_CRC,
                                 N_("the repaired rip, read back, is not the "
                                    "entry's (CRC %08lx, not %08lx)"),
                                 (unsigned long)k.crc, (unsigned long)want_crc);
        }
    }
    if (st != MADRIP_OK)
        remove_written(r);
    return st;
}

madrip_repair_report *madrip_repair_files(madrip_ctx *ctx,
                                          const madrip_repair_options *caller,
                                          madrip_error *err)
{
    madrip_repair_options own;
    madrip_repair_options_init(&own);
    const madrip_repair_options *o =
        madrip_sized_in(&own, sizeof(own), caller, REPAIR_OPTIONS_FIRST) ? &own
                                                                         : NULL;
    if (o && MADRIP_HAS_FIELD(caller, ctdb_parity_server))
        own.ctdb_parity_server = caller->ctdb_parity_server;
    if (!ctx || !o || !o->cue || !o->out_dir) {
        madrip_fail_arguments(err, __func__);
        return NULL;
    }
    madrip_repair_report *report = NULL;
    struct report *storage = calloc(1, sizeof(*storage));
    madrip_repair_report *r = storage ? &storage->pub : NULL;
    if (r)
        r->size = sizeof(*r);
    struct ripfiles rf;
    memset(&rf, 0, sizeof(rf));
    struct disc *d = calloc(1, sizeof(*d));
    ctdbfix *fix = NULL;
    madrip_ctdb *db = NULL;
    struct candidate *order = NULL;
    uint16_t *parity = NULL;
    ctdbfix_fix *fixes = NULL;
    size_t count = 0;
    uint32_t entry_crc = 0;
    madrip_status st = MADRIP_OK;
    if (!r || !d) {
        st = madrip_fail_memory(err);
        goto done;
    }
    if ((st = ripfiles_load(ctx, o->cue, o->log, o->find_log, &rf, err)) !=
        MADRIP_OK)
        goto done;
    OWN(r)->toc = rf.toc;
    r->toc = &OWN(r)->toc;
    r->toc_from_log = rf.toc_from_log;
    r->log_foreign = rf.foreign_log;
    r->files_renamed = rf.renamed;
    if (rf.log_path && !(r->log_path = madrip_strdup(rf.log_path))) {
        st = madrip_fail_memory(err);
        goto done;
    }
    r->outcome = MADRIP_REPAIR_NOT_REPAIRABLE;
    if (!find_disc(&rf, d, &r->why))
        goto report;
    for (int i = 0; i < d->count; i++)
        OWN(r)->tracks[r->track_count++] = (madrip_repair_track){
            .size = sizeof(madrip_repair_track), .number = d->tracks[i].number};
    uint64_t frames = d->to - d->from;
    if (!(fix = ctdbfix_new(2 * frames))) {
        madrip_fail(&r->why, MADRIP_ERR_UNSUPPORTED, MADRIP_E_REPAIR_SHORT,
                    N_("the disc's audio is too short to repair"));
        goto report;
    }
    r->outcome = MADRIP_REPAIR_FAILED;

    /* The CTDB first: no reading if it does not know the disc.  Its fuzzy
     * lookup: other TOCs' entries of the same audio can repair it too. */
    if (!(db = ctdb_fetch_fuzzy(ctx, &rf.toc, o->ctdb_server, o->cancel,
                                o->cancel_data, err)))
        goto done;
    r->entries = madrip_ctdb_count(db);
    if (!r->entries) {
        r->outcome = MADRIP_REPAIR_UNKNOWN;
        madrip_fail(&r->why, MADRIP_ERR_NOT_FOUND, MADRIP_E_CTDB_UNKNOWN,
                    N_("the CTDB does not know the disc"));
        goto report;
    }
    order = calloc(r->entries, sizeof(*order));
    if (!order) {
        st = madrip_fail_memory(err);
        goto done;
    }
    char toc[MADRIP_CTDB_TOC_SIZE] = "";
    madrip_ctdb_toc(&rf.toc, toc, sizeof(toc), NULL);
    int32_t sectors = (int32_t)(frames / MADRIP_FRAMES_PER_SECTOR);
    size_t usable = 0, same = 0;
    for (size_t i = 0; i < r->entries; i++) {
        const ctdb_entry *e = ctdb_entry_at(db, i);
        bool same_toc = !e->toc[0] || strcmp(e->toc, toc) == 0;
        same += same_toc;
        if (same_toc)
            r->total += e->confidence;
        /* Of other audio, it cannot repair this (CUETools' rule too). */
        if (e->audio_sectors && e->audio_sectors != sectors)
            continue;
        order[usable].e = e;
        order[usable++].same_toc = same_toc;
    }
    qsort(order, usable, sizeof(*order), by_confidence);
    if (usable > MAX_CANDIDATES)
        usable = MAX_CANDIDATES;
    if (!same) {
        /* Only other TOCs': the disc itself is not in the CTDB. */
        r->entries = 0;
        if (!usable) {
            r->outcome = MADRIP_REPAIR_UNKNOWN;
            madrip_fail(&r->why, MADRIP_ERR_NOT_FOUND, MADRIP_E_CTDB_UNKNOWN,
                        N_("the CTDB does not know the disc"));
            goto report;
        }
    } else {
        r->entries = same;
    }

    struct walk w = {o, 0, d->from, d->to, 0, 2 * frames, into_fix, fix};
    if ((st = walk_files(&rf, &w, err)) != MADRIP_OK)
        goto done;

    /* Where each entry is against the rip: one it is already?  These are
     * ctdbfix's offsets; the report's, as madrip_ctdb_result.shift, has
     * the other sign. */
    int32_t *offsets = calloc(usable ? usable : 1, sizeof(*offsets));
    bool *found = calloc(usable ? usable : 1, sizeof(*found));
    if (!offsets || !found) {
        free(offsets);
        free(found);
        st = madrip_fail_memory(err);
        goto done;
    }
    bool any_parity = false;
    for (size_t i = 0; i < usable; i++) {
        const ctdb_entry *e = order[i].e;
        bool exact = false;
        if (o->cancel && o->cancel(o->cancel_data)) {
            st = madrip_fail_cancelled(err);
            break;
        }
        int npar = e->syndromes;
        if (e->stride != CTDB_STRIDE_SAMPLES || !e->has_crc32 || npar < 2)
            continue;
        found[i] = ctdbfix_find_offset(fix, e->syndrome, npar, e->crc32,
                                       &offsets[i], &exact);
        if (found[i] && exact) {
            r->outcome = MADRIP_REPAIR_NOT_NEEDED;
            r->other_toc = !order[i].same_toc;
            r->entry_id = e->id;
            r->confidence = e->confidence;
            r->npar = (int)e->npar;
            r->offset = -offsets[i];
            break;
        }
    }
    /* Else the most confident one whose parity repairs it. */
    for (size_t i = 0; i < usable && st == MADRIP_OK &&
                       r->outcome != MADRIP_REPAIR_NOT_NEEDED;
         i++) {
        const ctdb_entry *e = order[i].e;
        if (!e->parity_url[0])
            continue;
        any_parity = true;
        if (!found[i]) {
            /* Not even its first column near enough to place it. */
            madrip_fail(&r->why, MADRIP_ERR_UNSUPPORTED,
                        MADRIP_E_REPAIR_DAMAGED,
                        N_("too much is damaged to repair it from entry %lu, "
                           "or it is not its rip"),
                        (unsigned long)e->id);
            continue;
        }
        free(parity);
        parity = NULL;
        if ((st = ctdb_fetch_parity(ctx, e, o->ctdb_server,
                                    o->ctdb_parity_server, o->cancel,
                                    o->cancel_data, &parity, err)) != MADRIP_OK)
            break;
        if (ctdbfix_decode(fix, parity, (int)e->npar, e->crc32, offsets[i],
                           &fixes, &count)) {
            r->outcome = MADRIP_REPAIR_DONE;
            r->other_toc = !order[i].same_toc;
            r->entry_id = e->id;
            r->confidence = e->confidence;
            r->npar = (int)e->npar;
            r->offset = -offsets[i];
            r->words_fixed = (int64_t)count;
            entry_crc = e->crc32;
            break;
        }
        madrip_fail(&r->why, MADRIP_ERR_UNSUPPORTED, MADRIP_E_REPAIR_DAMAGED,
                    N_("too much is damaged to repair it from entry %lu, or "
                       "it is not its rip"),
                    (unsigned long)e->id);
    }
    free(offsets);
    free(found);
    if (st != MADRIP_OK)
        goto done;
    if (r->outcome == MADRIP_REPAIR_FAILED && !any_parity) {
        r->outcome = MADRIP_REPAIR_NO_PARITY;
        madrip_fail(&r->why, MADRIP_ERR_NOT_FOUND, MADRIP_E_REPAIR_NO_PARITY,
                    N_("the CTDB has no parity data for this rip's entries"));
    }
    if (r->outcome != MADRIP_REPAIR_DONE)
        goto report;

    /* What changed in each track. */
    for (size_t i = 0; i < count; i++) {
        uint64_t frame = d->from + fixes[i].word / 2;
        if (i && fixes[i - 1].word / 2 == fixes[i].word / 2)
            continue;
        for (int t = 0; t < d->count; t++)
            if (frame >= d->tracks[t].from && frame < d->tracks[t].to)
                OWN(r)->tracks[t].samples_fixed++;
    }
    if ((st = write_rip(ctx, o, &rf, d, fixes, count, fix, -r->offset,
                        entry_crc, r, err)) != MADRIP_OK)
        goto done;

report:
    report = r;
    r = NULL;
    madrip_clear_error(err);

done:
    madrip_repair_report_free(r);
    ripfiles_free(&rf);
    free(d);
    ctdbfix_free(fix);
    madrip_ctdb_free(db);
    free(order);
    free(parity);
    free(fixes);
    return report;
}
