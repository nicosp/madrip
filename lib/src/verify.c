/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Verifying a rip from its files (ripfiles.c reads them): the files are
 * read once, in order, each sample going to the checksums of the track it
 * is in.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "compat.h"
#include "internal.h"
#include "pcm_private.h"
#include "ripfiles.h"

#include <madrip/verify.h>
#include <madrip/core.h>
#include <madrip/analysis.h>
#include <madrip/accuraterip.h>
#include <madrip/ctdb.h>
#include <madrip/rip.h>

/* ------------------------------------------------------------------ */
/* Verifying                                                           */
/* ------------------------------------------------------------------ */

void madrip_verify_options_init_sized(madrip_verify_options *o, size_t size)
{
    if (!o || size < sizeof(o->size))
        return;
    memset(o, 0, size);
    o->size = size;
    if (MADRIP_HAS_FIELD(o, verify)) {
        o->verify[0] = MADRIP_VERIFY_ACCURATERIP;
        o->verify[1] = MADRIP_VERIFY_CTDB;
    }
    MADRIP_SET_DEFAULT(o, verify_count, 2);
    MADRIP_SET_DEFAULT(o, find_log, true);
}

/* The first version's fields, 0.1's: all of them. */
#define VERIFY_OPTIONS_FIRST                                                   \
    MADRIP_FIELD_END(madrip_verify_options, progress_data)

/* The report, and what the databases said of its tracks, which its
 * tracks point to. */
struct report {
    madrip_verify_report pub; /* first: a report is its storage */
    madrip_verify_track tracks[MADRIP_MAX_TRACKS];
    madrip_verify_data_track data[MADRIP_MAX_TRACKS];
    madrip_accuraterip_result ar[MADRIP_MAX_TRACKS];
    madrip_ctdb_result ctdb[MADRIP_MAX_TRACKS];
    madrip_toc toc; /* what pub.toc points to */
};

#define OWN(r) ((struct report *)(r))

const madrip_verify_track *madrip_verify_track_at(const madrip_verify_report *r,
                                                  size_t index)
{
    return r && index < r->count ? &((const struct report *)r)->tracks[index]
                                 : NULL;
}

const madrip_verify_data_track *
madrip_verify_data_track_at(const madrip_verify_report *r, size_t index)
{
    return r && index < r->data_count ? &((const struct report *)r)->data[index]
                                      : NULL;
}

void madrip_verify_report_free(madrip_verify_report *r)
{
    if (!r)
        return;
    for (size_t i = 0; i < r->count; i++)
        madrip_free_const(OWN(r)->tracks[i].path);
    for (size_t i = 0; i < r->data_count; i++)
        madrip_free_const(OWN(r)->data[i].path);
    madrip_free_const(r->log_path);
    free(r);
}

/* ------------------------------------------------------------------ */
/* Data tracks                                                         */
/* ------------------------------------------------------------------ */

/* @file's last part, in the directory @beside_path is in. */
static char *beside_file(const char *beside_path, const char *file)
{
    const char *base = file;
    for (const char *p = file; *p; p++)
        if (*p == '/' || *p == '\\')
            base = p + 1;
    size_t dir = strlen(beside_path);
    while (dir && beside_path[dir - 1] != '/' && beside_path[dir - 1] != '\\')
        dir--;
    size_t n = strlen(base);
    char *path = malloc(dir + n + 1);
    if (path) {
        memcpy(path, beside_path, dir);
        memcpy(path + dir, base, n + 1);
    }
    return path;
}

/* Read @d's file: its CRC32, and a raw one's sectors against their EDC. */
static void check_data_file(madrip_verify_data_track *d)
{
    FILE *f = madrip_fopen(d->path, "rb");
    if (!f)
        return;
    d->found = true;
    uint32_t table[256];
    if (d->raw)
        madrip_edc_init(table);
    enum { SECTOR = 2352, CHUNK = 64 * SECTOR };
    unsigned char *buf = malloc(CHUNK);
    uint64_t bytes = 0;
    uint32_t crc = 0;
    size_t n;
    while (buf && (n = fread(buf, 1, CHUNK, f)) > 0) {
        crc = madrip_crc32(crc, buf, n);
        for (size_t i = 0; d->raw && i + SECTOR <= n; i += SECTOR) {
            bool has = false;
            if (!madrip_edc_check(table, buf + i, &has))
                d->edc_errors++;
            d->edc_checked += has;
        }
        bytes += n;
    }
    free(buf);
    fclose(f);
    d->crc32 = crc;
    d->whole = !d->raw || bytes % SECTOR == 0;
    d->sectors = (int32_t)(bytes / (d->raw ? SECTOR : 2048));
    d->log_matches = d->in_log && d->crc32 == d->log_crc32;
}

/* The data tracks: the log's kept ones, beside it, and the cue sheet's
 * raw ones (a mixed-mode disc's, which it has as BINARY MODEn/2352). */
static madrip_status check_data(const struct ripfiles *rf,
                                madrip_verify_report *r, madrip_error *err)
{
    const madrip_rip_log *log = rf->log;
    const struct cue *c = rf->cue;
    for (int n = 1; n <= MADRIP_MAX_TRACKS; n++) {
        bool logged = log && rf->log_path && log->data[n].kept;
        const struct cue_track *t = NULL;
        for (int i = 0; i < c->track_count && !t; i++)
            if (c->tracks[i].number == n && !c->tracks[i].audio &&
                c->tracks[i].sector_bytes == 2352)
                t = &c->tracks[i];
        if (!logged && !t)
            continue;
        madrip_verify_data_track *d = &OWN(r)->data[r->data_count++];
        d->size = sizeof(*d);
        d->number = n;
        if (logged) {
            d->mode = log->data[n].mode;
            d->raw = log->data[n].raw;
            d->extracted = log->data[n].extracted;
            d->in_log = log->data[n].has_crc;
            d->log_crc32 = log->data[n].crc32;
            d->path = beside_file(rf->log_path, log->data[n].file);
        } else {
            d->raw = true;
            d->mode = t->mode;
            d->path = madrip_strdup(c->files[t->file1].path);
        }
        if (!d->path)
            return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
        if (d->extracted)
            continue;
        check_data_file(d);
        if (!d->found || !d->whole || d->edc_errors ||
            (d->in_log && !d->log_matches))
            r->data_problems++;
    }
    return MADRIP_OK;
}

/* A track's span on the timeline, in frames, and its checksums. */
struct span {
    uint64_t from, to;
    madrip_checksum sum;
    shift_capture cap;  /* for other pressings */
    int nth;            /* among the audio tracks, from 1 */
    madrip_verify_track *track;
    /* AccurateRip's v2 shifted, from a second pass. */
    bool ar_again;
    shift_ar_pass ar_pass;
};

struct pass {
    struct span *spans;
    int count, at;
    uint64_t pos;          /* frames into the timeline */
    uint64_t total;
    const madrip_verify_options *o;
    bool again; /* the second pass: to the spans' ar_pass alone */
};

static madrip_status feed(void *opaque, const int16_t *samples, size_t frames,
                          madrip_error *err)
{
    struct pass *p = opaque;
    if (p->o->cancel && p->o->cancel(p->o->cancel_data))
        return madrip_set_error(err, MADRIP_ERR_CANCELLED, "stopped");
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
        const int16_t *at = samples + 2 * (a - p->pos);
        if (p->again) {
            if (s->ar_again)
                shift_ar_pass_sink(&s->ar_pass, at, (size_t)(b - a), NULL);
        } else {
            madrip_checksum_sink(&s->sum, at, (size_t)(b - a), NULL);
            shift_capture_sink(&s->cap, at, (size_t)(b - a), NULL);
        }
        pos = b;
    }
    p->pos = end;
    madrip_frames_progress(p->o->progress, p->o->progress_data, p->pos,
                           p->total);
    return MADRIP_OK;
}

static madrip_status feed_silence(struct pass *p, uint64_t frames,
                                  madrip_error *err)
{
    static const int16_t zeros[2 * 1024] = {0};
    while (frames) {
        size_t n = frames < 1024 ? (size_t)frames : 1024;
        madrip_status st = feed(p, zeros, n, err);
        if (st != MADRIP_OK)
            return st;
        frames -= n;
    }
    return MADRIP_OK;
}

static madrip_status ask_databases(madrip_ctx *ctx,
                                   const madrip_verify_options *o,
                                   madrip_verify_report *r,
                                   madrip_accuraterip **ar, madrip_ctdb **ctdb,
                                   madrip_error *err)
{
    for (size_t i = 0; i < o->verify_count; i++) {
        madrip_error e;
        madrip_status st;
        if (o->verify[i] == MADRIP_VERIFY_ACCURATERIP) {
            madrip_fetch_options fo;
            madrip_fetch_options_init(&fo);
            fo.server = o->accuraterip_server;
            fo.cancel = o->cancel;
            fo.cancel_data = o->cancel_data;
            *ar = madrip_accuraterip_fetch(ctx, &OWN(r)->toc, &fo, &e);
            st = *ar ? MADRIP_OK : e.status;
            if (st == MADRIP_ERR_CANCELLED)
                return madrip_set_error(err, st, "%s", e.message);
            r->accuraterip = st != MADRIP_OK ? MADRIP_DB_UNREACHABLE
                             : madrip_accuraterip_count(*ar)
                                 ? MADRIP_DB_KNOWN
                                 : MADRIP_DB_UNKNOWN;
            if (st != MADRIP_OK)
                snprintf(r->accuraterip_problem, sizeof(r->accuraterip_problem),
                         "%s", e.message);
        } else if (o->verify[i] == MADRIP_VERIFY_CTDB) {
            madrip_fetch_options fo;
            madrip_fetch_options_init(&fo);
            fo.server = o->ctdb_server;
            fo.cancel = o->cancel;
            fo.cancel_data = o->cancel_data;
            *ctdb = madrip_ctdb_fetch(ctx, &OWN(r)->toc, &fo, &e);
            st = *ctdb ? MADRIP_OK : e.status;
            if (st == MADRIP_ERR_CANCELLED)
                return madrip_set_error(err, st, "%s", e.message);
            r->ctdb = st != MADRIP_OK            ? MADRIP_DB_UNREACHABLE
                      : madrip_ctdb_count(*ctdb) ? MADRIP_DB_KNOWN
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

/* AccurateRip's rips of another pressing, shifted: by v1, at any shift;
 * by v2 too, at the shifts the second pass took. */
static bool other_pressing(struct span *s, const madrip_accuraterip *ar,
                           madrip_verify_track *t)
{
    shift_result found;
    shift_search_ar(&s->cap, t->sums.accuraterip_v1, ar, s->nth, &found);
    if (!found.found && s->ar_again)
        shift_ar_pass_result(&s->ar_pass, ar, s->nth, &found);
    if (!found.found)
        return false;
    t->shifted = true;
    t->shift = found.shift;
    t->shift_confidence = found.confidence;
    t->shift_total = found.total;
    return true;
}

/* Does the track need AccurateRip's checksums shifted, from a second
 * pass (where its pressings' sector 450, and the CTDB's rips, say)?  If
 * so, the pass is set up for it. */
static bool wants_ar_again(const madrip_verify_options *o,
                           const madrip_accuraterip *ar,
                           const madrip_ctdb *ctdb, struct span *s)
{
    const madrip_verify_track *t = s->track;
    bool asks = false;
    for (size_t i = 0; i < o->verify_count; i++)
        asks |= o->verify[i] == MADRIP_VERIFY_ACCURATERIP;
    if (!asks || !ar || !madrip_accuraterip_count(ar) || t->deemphasized)
        return false;
    madrip_accuraterip_result a;
    madrip_ar_verify_into(ar, s->nth, &t->sums, &a);
    if (a.accurate || a.silent || !a.in_database)
        return false;
    shift_result found;
    shift_search_ar(&s->cap, t->sums.accuraterip_v1, ar, s->nth, &found);
    return !found.found && shift_ar_pass_init(&s->ar_pass, &s->cap, ar, s->nth,
                                              ctdb, t->sums.ctdb_crc32);
}

/* The files, one pass over them all, to @p's spans. */
static madrip_status pass_files(struct cue *c, struct pass *p,
                                madrip_error *err)
{
    madrip_status st = MADRIP_OK;
    for (int i = 0; i < c->file_count && st == MADRIP_OK; i++) {
        struct cue_file *f = &c->files[i];
        uint64_t base = (uint64_t)f->base * MADRIP_FRAMES_PER_SECTOR;
        if (base > p->pos)
            st = feed_silence(p, base - p->pos, err);
        if (st != MADRIP_OK)
            break;
        if (f->kind == FILE_SKIP)
            p->pos += f->frames;
        else
            st = ripfiles_read_file(f, feed, p, err);
    }
    return st;
}

static void judge(const madrip_verify_options *o, const madrip_toc *toc,
                  const madrip_accuraterip *ar, const madrip_ctdb *ctdb,
                  madrip_verify_report *r, struct span *s)
{
    madrip_verify_track *t = s->track;
    struct report *own = (struct report *)r; /* its first member */
    int nth = 0;
    ripfiles_audio_track(toc, t->number, &nth);
    if (t->in_log && !t->deemphasized) {
        t->log_matches = t->log_crc32 == t->sums.crc32;
        r->log_mismatches += !t->log_matches;
    }
    if (t->deemphasized) {
        r->deemphasized++;
        return;
    }
    for (size_t i = 0; i < o->verify_count && !t->verified; i++) {
        madrip_verify_method m = o->verify[i];
        if (m == MADRIP_VERIFY_ACCURATERIP && ar &&
            madrip_accuraterip_count(ar)) {
            madrip_accuraterip_result *a = &own->ar[t - own->tracks];
            madrip_ar_verify_into(ar, nth, &t->sums, a);
            t->ar = a;
            t->ar_checked = true;
            t->verified = a->accurate || (a->in_database && !a->silent &&
                                          other_pressing(s, ar, t));
        } else if (m == MADRIP_VERIFY_CTDB && ctdb && madrip_ctdb_count(ctdb)) {
            madrip_ctdb_result *c = &own->ctdb[t - own->tracks];
            shift_ctdb_verify(&s->cap, ctdb, nth, t->sums.ctdb_crc32, c);
            t->ctdb = c;
            t->ctdb_checked = true;
            t->verified = c->accurate;
        }
        if (t->verified)
            t->verified_by = m;
    }
    r->verified += t->verified;
}

madrip_verify_report *madrip_verify_files(madrip_ctx *ctx,
                                          const madrip_verify_options *caller,
                                          madrip_error *err)
{
    madrip_verify_options own;
    madrip_verify_options_init(&own);
    const madrip_verify_options *o =
        madrip_sized_in(&own, sizeof(own), caller, VERIFY_OPTIONS_FIRST) ? &own
                                                                         : NULL;
    if (!ctx || !o || !o->cue) {
        madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                         "no context, options (of a size madrip knows) or "
                         "cue sheet");
        return NULL;
    }
    madrip_verify_report *report = NULL;
    struct report *storage = calloc(1, sizeof(*storage));
    madrip_verify_report *r = storage ? &storage->pub : NULL;
    if (r)
        r->size = sizeof(*r);
    struct ripfiles rf = {0};
    struct cue *c = NULL;
    madrip_rip_log *log = NULL;
    struct span *spans = calloc(MADRIP_MAX_TRACKS, sizeof(*spans));
    madrip_accuraterip *ar = NULL;
    madrip_ctdb *ctdb = NULL;
    madrip_status st = MADRIP_OK;
    if (!r || !spans) {
        st = madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
        goto done;
    }

    if ((st = ripfiles_load(o->cue, o->log, o->find_log, &rf, err)) !=
        MADRIP_OK)
        goto done;
    c = rf.cue;
    log = rf.log;
    OWN(r)->toc = rf.toc;
    r->toc = &OWN(r)->toc;
    r->toc_from_log = rf.toc_from_log;
    r->log_foreign = rf.foreign_log;
    r->log_check = rf.log_path ? rf.log_check : MADRIP_RIP_LOG_CHECK_UNSIGNED;
    if (rf.log_path && !(r->log_path = madrip_strdup(rf.log_path))) {
        st = madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
        goto done;
    }

    /* The tracks to check: the cue sheet's audio ones, as long as the TOC
     * says; in the files, all of them. */
    int first_audio = 0, last_audio = 0;
    for (int i = 0; i < OWN(r)->toc.track_count; i++)
        if (OWN(r)->toc.tracks[i].audio) {
            if (!first_audio)
                first_audio = OWN(r)->toc.tracks[i].number;
            last_audio = OWN(r)->toc.tracks[i].number;
        }
    int count = 0;
    for (int i = 0; i < c->track_count; i++) {
        const struct cue_track *t = &c->tracks[i];
        if (!t->audio)
            continue;
        int nth;
        const madrip_track *k =
            ripfiles_audio_track(&OWN(r)->toc, t->number, &nth);
        if (!k)
            continue;
        int32_t at = c->files[t->file1].base + t->index1;
        if (at + k->length > c->end) {
            st = madrip_set_error(err, MADRIP_ERR_PARSE,
                                  "the files end before track %d does",
                                  t->number);
            goto done;
        }
        madrip_verify_track *ft = &OWN(r)->tracks[count];
        ft->size = sizeof(*ft);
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
        madrip_ctdb_track_window(&OWN(r)->toc, nth, &skip_start, &skip_end);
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
    const uint64_t total = (uint64_t)c->end * MADRIP_FRAMES_PER_SECTOR;
    struct pass p = {spans, count, 0, 0, total, o, false};
    if ((st = pass_files(c, &p, err)) != MADRIP_OK)
        goto done;
    bool again = false;
    for (int i = 0; i < count; i++) {
        madrip_checksum_result(&spans[i].sum, &spans[i].track->sums);
        neighbours(spans, count, i);
    }
    for (int i = 0; i < count; i++)
        again |= spans[i].ar_again = wants_ar_again(o, ar, ctdb, &spans[i]);
    /* A second, for AccurateRip's v2 rips shifted: a CD-R written with
     * another offset, or another pressing, of which AccurateRip has newer
     * rippers' rips alone. */
    if (again) {
        struct pass p2 = {spans, count, 0, 0, total, o, true};
        if ((st = pass_files(c, &p2, err)) != MADRIP_OK)
            goto done;
    }
    for (int i = 0; i < count; i++)
        judge(o, &OWN(r)->toc, ar, ctdb, r, &spans[i]);
    if ((st = check_data(&rf, r, err)) != MADRIP_OK)
        goto done;
    report = r;
    r = NULL;
    madrip_clear_error(err);

done:
    madrip_verify_report_free(r);
    ripfiles_free(&rf);
    for (int i = 0; spans && i < MADRIP_MAX_TRACKS; i++)
        shift_capture_free(&spans[i].cap);
    free(spans);
    madrip_accuraterip_free(ar);
    madrip_ctdb_free(ctdb);
    return report;
}
