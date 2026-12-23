/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <inttypes.h>

#include "app_internal.h"
#include "buffer.h"

#include <madrip-app/report.h>
#include <madrip/core.h>
#include <madrip/accuraterip.h>
#include <madrip/ctdb.h>
#include <madrip/rip.h>

static void data_track(app_buf *b, const madrip_rip_track *t)
{
    app_buf_printf(b, "Track %02d: data, Mode %d, %d sectors kept", t->number,
                   t->data->mode, t->data->sectors);
    if (t->data->left_out)
        app_buf_printf(b, " (%d of run-out left out)", t->data->left_out);
    if (t->iso->shift)
        app_buf_printf(b, ", %d addresses counted from the track",
                       t->iso->addresses);
    if (t->extracted)
        app_buf_printf(b, ", %d files copied out", t->files->files);
    app_buf_printf(b, "\n          %s  CRC32 %08X\n",
                   t->paths[0] ? t->paths[0] : "", t->data->crc32);
    if (t->data->edc_checked)
        app_buf_printf(b, "          EDC: %s\n",
                       t->data->edc_errors ? "sectors NOT as it says: misread"
                                           : "every sector as it says");
}

char *madrip_app_report_track(const madrip_rip_track *t, bool replaygain)
{
    app_buf b = {0};
    if (!t)
        return NULL;
    if (t->is_data) {
        data_track(&b, t);
        return app_buf_take(&b);
    }
    const madrip_read_stats *stats = t->stats;
    if (t->kept) {
        app_buf_printf(&b,
                       "Track %02d: kept from the rip before, not read again\n",
                       t->number);
    } else {
        app_buf_printf(&b, "Track %02d: %d sectors", t->number, stats->sectors);
        if (stats->read_errors || stats->fixups || stats->drift)
            app_buf_printf(&b, ", %d read errors, %d fixups, %d drift",
                           stats->read_errors, stats->fixups, stats->drift);
        app_buf_printf(&b, "%s\n", stats->skips ? "" : ", ok");
    }
    if (stats->cache_errors)
        app_buf_printf(&b,
                       "          Paranoia: the drive answered from its cache "
                       "(%d times)\n",
                       stats->cache_errors);
    app_buf_printf(&b, "          AccurateRip v1 %08X  v2 %08X  CRC32 %08X\n",
                   t->sums->accuraterip_v1, t->sums->accuraterip_v2,
                   t->sums->crc32);
    if (t->plain && !t->plain_failed)
        app_buf_printf(&b,
                       "          Read plainly%s: the databases vouch for it\n",
                       stats->c2 ? " (C2: no sector flagged)" : "");
    if (t->read_count > 1) {
        /* Read again after the disc's first pass: each read, the kept
         * one last. */
        app_buf_printf(&b, "          Reads:");
        for (size_t i = 0; i < t->read_count; i++) {
            const madrip_rip_track_read *x = madrip_rip_track_read_at(t, i);
            app_buf_printf(&b, "%s %08X (%s", i ? "," : "", x->crc32,
                           x->paranoia ? "paranoia" : "plain");
            if (x->c2_sectors)
                app_buf_printf(&b, ", C2 flagging %d sectors", x->c2_sectors);
            app_buf_printf(&b, "%s)",
                           i == t->read_count - 1 &&
                                   !(t->by_sectors && t->sectors_differed)
                               ? ", kept"
                               : "");
        }
        if (t->by_sectors && !t->sectors_differed)
            app_buf_printf(&b, "\n          Each sector read alike %d times\n",
                           t->agreeing);
        else if (t->by_sectors)
            app_buf_printf(
                &b,
                "\n          %d sectors read differently: %d read again "
                "(%d rounds), until %d agreed%s; kept %08X\n",
                t->sectors_differed, t->sectors_reread, t->sector_rounds,
                t->agreeing,
                t->sectors_paranoia ? ", the rest by paranoia" : "",
                t->sums->crc32);
        if (t->by_sectors) {
            if (t->first_read_shift)
                app_buf_printf(
                    &b,
                    "          The first read was %+d samples off the reads "
                    "kept, all of it\n",
                    t->first_read_shift);
        } else
            app_buf_printf(
                &b, "\n          %d of %zu the same%s\n", t->agreeing,
                t->read_count,
                t->secure_unresolved ? ": too few, the last kept, NOT exact"
                : t->secure_fallback ? ": plain reads disagreed, paranoia's "
                                       "kept"
                : t->reads_differed  ? ", the others differ"
                                     : "");
        if (t->cache_hits)
            app_buf_printf(
                &b,
                "          The drive answered from its cache %d times "
                "before a read again: more other audio read\n",
                t->cache_hits);
        if (t->secure_cache_risk)
            app_buf_printf(
                &b, "          Too little other audio between its reads: "
                    "one may be the drive's cache's\n");
    }
    if (t->repaired_samples)
        app_buf_printf(&b,
                       "          Repaired: %" PRId64
                       " samples, from the CTDB's parity "
                       "data\n",
                       t->repaired_samples);
    if (t->deemphasized)
        app_buf_printf(&b, "          De-emphasised\n");
    if (replaygain && t->gain->valid)
        app_buf_printf(
            &b,
            "          ReplayGain %+.2f dB, peak %.6f (true peak %.6f), "
            "%.2f LUFS\n",
            t->gain->gain, t->gain->peak, t->gain->true_peak,
            t->gain->loudness);
    else if (replaygain)
        app_buf_printf(&b, "          ReplayGain: silence, no gain\n");
    if (t->ar_checked) {
        const madrip_accuraterip_result *ar = t->ar;
        if (ar->accurate)
            app_buf_printf(
                &b,
                "          AccurateRip: accurate, confidence %d (v2) + "
                "%d (v1) of %d\n",
                ar->confidence_v2, ar->confidence_v1, ar->total);
        else if (ar->silent)
            app_buf_printf(
                &b, "          AccurateRip: digital silence, which it does "
                    "not check\n");
        else if (ar->in_database)
            app_buf_printf(&b,
                           "          AccurateRip: no match among %d rips\n",
                           ar->total);
        else
            app_buf_printf(&b, "          AccurateRip: not in the database\n");
    }
    if (t->ctdb_checked) {
        const madrip_ctdb_result *c = t->ctdb;
        if (c->accurate && c->confidence_unshifted != c->confidence) {
            app_buf_printf(
                &b,
                "          CTDB: accurate, confidence %d of %d (%d at this "
                "offset",
                c->confidence, c->total, c->confidence_unshifted);
            /* Where the others matched: the shift most did at, the
             * rest. */
            int32_t at = 0;
            if (MADRIP_HAS_FIELD(c, shift_confidence) && c->shift_confidence) {
                at = c->shift_confidence;
                app_buf_printf(&b, ", %d at %+d samples", at, c->shift);
            }
            if (at && c->confidence_unshifted + at < c->confidence)
                app_buf_printf(&b, ", %d at others",
                               c->confidence - c->confidence_unshifted - at);
            app_buf_printf(&b, ")\n");
        } else if (c->accurate)
            app_buf_printf(&b,
                           "          CTDB: accurate, confidence %d of %d\n",
                           c->confidence, c->total);
        else if (c->in_database)
            app_buf_printf(&b, "          CTDB: no match among %d rips\n",
                           c->total);
        else
            app_buf_printf(&b, "          CTDB: not in the database\n");
    }
    const char *by = t->verified_by == MADRIP_VERIFY_ACCURATERIP ? "AccurateRip"
                                                                 : "the CTDB";
    if (t->verified && t->shifted)
        app_buf_printf(
            &b,
            "          Verified by %s, by another pressing's rips (%d of "
            "%d), %+d samples apart\n",
            by, t->shift_confidence, t->shift_total, t->shift);
    else if (t->verified)
        app_buf_printf(&b, "          Verified by %s\n", by);
    else
        app_buf_printf(&b, "          Not verified%s\n",
                       t->contradicted
                           ? ": a database knows it, and none of its rips "
                             "matches"
                           : "");
    return app_buf_take(&b);
}
