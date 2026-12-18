/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <madrip-app/report.h>
#include <madrip/core.h>
#include <madrip/accuraterip.h>
#include <madrip/ctdb.h>
#include <madrip/rip.h>

/* A string grown as it is written; NULL once out of memory. */
typedef struct {
    char *s;
    size_t len, cap;
} text;

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 2, 3)))
#endif
static void add(text *t, const char *fmt, ...)
{
    if (!t->s && t->cap)
        return; /* out of memory already */
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0)
        return;
    if (t->len + (size_t)n + 1 > t->cap) {
        size_t cap = t->cap ? t->cap : 256;
        while (t->len + (size_t)n + 1 > cap)
            cap *= 2;
        char *s = realloc(t->s, cap);
        if (!s) {
            free(t->s);
            t->s = NULL;
            t->cap = 1;
            return;
        }
        t->s = s;
        t->cap = cap;
    }
    va_start(ap, fmt);
    vsnprintf(t->s + t->len, t->cap - t->len, fmt, ap);
    va_end(ap);
    t->len += (size_t)n;
}

static void data_track(text *b, const madrip_rip_track *t)
{
    add(b, "Track %02d: data, Mode %d, %d sectors kept", t->number,
        t->data->mode, t->data->sectors);
    if (t->data->left_out)
        add(b, " (%d of run-out left out)", t->data->left_out);
    if (t->iso->shift)
        add(b, ", %d addresses counted from the track", t->iso->addresses);
    if (t->extracted)
        add(b, ", %d files copied out", t->files->files);
    add(b, "\n          %s  CRC32 %08X\n", t->paths[0] ? t->paths[0] : "",
        t->data->crc32);
    if (t->data->edc_checked)
        add(b, "          EDC: %s\n",
            t->data->edc_errors ? "sectors NOT as it says: misread"
                                : "every sector as it says");
}

char *madrip_app_report_track(const madrip_rip_track *t, bool replaygain)
{
    text b = {0};
    if (!t)
        return NULL;
    if (t->is_data) {
        data_track(&b, t);
        return b.s;
    }
    const madrip_read_stats *stats = t->stats;
    if (t->kept) {
        add(&b, "Track %02d: kept from the rip before, not read again\n",
            t->number);
    } else {
        add(&b, "Track %02d: %d sectors", t->number, stats->sectors);
        if (stats->read_errors || stats->fixups || stats->drift)
            add(&b, ", %d read errors, %d fixups, %d drift", stats->read_errors,
                stats->fixups, stats->drift);
        add(&b, "%s\n", stats->skips ? "" : ", ok");
    }
    if (stats->cache_errors)
        add(&b,
            "          Paranoia: the drive answered from its cache "
            "(%d times)\n",
            stats->cache_errors);
    add(&b, "          AccurateRip v1 %08X  v2 %08X  CRC32 %08X\n",
        t->sums->accuraterip_v1, t->sums->accuraterip_v2, t->sums->crc32);
    if (t->plain && !t->plain_failed)
        add(&b, "          Read plainly%s: the databases vouch for it\n",
            stats->c2 ? " (C2: no sector flagged)" : "");
    if (t->read_count > 1) {
        /* Read again after the disc's first pass: each read, the kept
         * one last. */
        add(&b, "          Reads:");
        for (size_t i = 0; i < t->read_count; i++) {
            const madrip_rip_track_read *x = madrip_rip_track_read_at(t, i);
            add(&b, "%s %08X (%s", i ? "," : "", x->crc32,
                x->paranoia ? "paranoia" : "plain");
            if (x->c2_sectors)
                add(&b, ", C2 flagging %d sectors", x->c2_sectors);
            add(&b, "%s)",
                i == t->read_count - 1 &&
                        !(t->by_sectors && t->sectors_differed)
                    ? ", kept"
                    : "");
        }
        if (t->by_sectors && !t->sectors_differed)
            add(&b, "\n          Each sector read alike %d times\n",
                t->agreeing);
        else if (t->by_sectors)
            add(&b,
                "\n          %d sectors read differently: %d read again "
                "(%d rounds), until %d agreed%s; kept %08X\n",
                t->sectors_differed, t->sectors_reread, t->sector_rounds,
                t->agreeing,
                t->sectors_paranoia ? ", the rest by paranoia" : "",
                t->sums->crc32);
        if (t->by_sectors && t->first_read_shift)
            add(&b,
                "          The first read was %+d samples off the reads "
                "kept, all of it\n",
                t->first_read_shift);
        else
            add(&b, "\n          %d of %zu the same%s\n", t->agreeing,
                t->read_count,
                t->secure_unresolved ? ": too few, the last kept, NOT exact"
                : t->secure_fallback ? ": plain reads disagreed, paranoia's "
                                       "kept"
                : t->reads_differed  ? ", the others differ"
                                     : "");
        if (t->cache_hits)
            add(&b,
                "          The drive answered from its cache %d times "
                "before a read again: more other audio read\n",
                t->cache_hits);
        if (t->secure_cache_risk)
            add(&b, "          Too little other audio between its reads: "
                    "one may be the drive's cache's\n");
    }
    if (t->repaired_samples)
        add(&b,
            "          Repaired: %" PRId64 " samples, from the CTDB's parity "
            "data\n",
            t->repaired_samples);
    if (t->deemphasized)
        add(&b, "          De-emphasised\n");
    if (replaygain && t->gain->valid)
        add(&b,
            "          ReplayGain %+.2f dB, peak %.6f (true peak %.6f), "
            "%.2f LUFS\n",
            t->gain->gain, t->gain->peak, t->gain->true_peak,
            t->gain->loudness);
    else if (replaygain)
        add(&b, "          ReplayGain: silence, no gain\n");
    if (t->ar_checked) {
        const madrip_accuraterip_result *ar = t->ar;
        if (ar->accurate)
            add(&b,
                "          AccurateRip: accurate, confidence %d (v2) + "
                "%d (v1) of %d\n",
                ar->confidence_v2, ar->confidence_v1, ar->total);
        else if (ar->silent)
            add(&b, "          AccurateRip: digital silence, which it does "
                    "not check\n");
        else if (ar->in_database)
            add(&b, "          AccurateRip: no match among %d rips\n",
                ar->total);
        else
            add(&b, "          AccurateRip: not in the database\n");
    }
    if (t->ctdb_checked) {
        const madrip_ctdb_result *c = t->ctdb;
        if (c->accurate && c->confidence_unshifted != c->confidence) {
            add(&b,
                "          CTDB: accurate, confidence %d of %d (%d at this "
                "offset",
                c->confidence, c->total, c->confidence_unshifted);
            /* Where the others matched: the shift most did at, the
             * rest. */
            int32_t at = 0;
            if (MADRIP_HAS_FIELD(c, shift_confidence) && c->shift_confidence) {
                at = c->shift_confidence;
                add(&b, ", %d at %+d samples", at, c->shift);
            }
            if (at && c->confidence_unshifted + at < c->confidence)
                add(&b, ", %d at others",
                    c->confidence - c->confidence_unshifted - at);
            add(&b, ")\n");
        } else if (c->accurate)
            add(&b, "          CTDB: accurate, confidence %d of %d\n",
                c->confidence, c->total);
        else if (c->in_database)
            add(&b, "          CTDB: no match among %d rips\n", c->total);
        else
            add(&b, "          CTDB: not in the database\n");
    }
    const char *by = t->verified_by == MADRIP_VERIFY_ACCURATERIP ? "AccurateRip"
                                                                 : "the CTDB";
    if (t->verified && t->shifted)
        add(&b,
            "          Verified by %s, by another pressing's rips (%d of "
            "%d), %+d samples apart\n",
            by, t->shift_confidence, t->shift_total, t->shift);
    else if (t->verified)
        add(&b, "          Verified by %s\n", by);
    else
        add(&b, "          Not verified%s\n",
            t->contradicted ? ": a database knows it, and none of its rips "
                              "matches"
                            : "");
    return b.s;
}
