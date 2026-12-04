/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Secure reads' rules (secure.h).
 */

#include "secure.h"

int secure_passes(int algorithm, int passes)
{
    int least = algorithm == MADRIP_SECURE_REREAD ? 2 : 1;
    if (passes <= 0)
        return least;
    return passes < least               ? least
           : passes > MADRIP_PASSES_MAX ? MADRIP_PASSES_MAX
                                        : passes;
}

int secure_max_reads(int passes)
{
    return 2 * passes;
}

bool secure_counts(const madrip_track_read *read)
{
    return read->paranoia || read->c2_sectors == 0;
}

int secure_agreeing(const madrip_track_read *reads, int count, uint32_t crc32)
{
    int n = 0;
    for (int i = 0; i < count; i++)
        n += secure_counts(&reads[i]) && reads[i].crc32 == crc32;
    return n;
}

secure_step secure_next(const madrip_track_read *reads, int count,
                        int algorithm, int passes)
{
    const madrip_track_read *last = &reads[count - 1];
    bool reread = algorithm == MADRIP_SECURE_REREAD;
    /* Re-read: paranoia's read, when plain ones failed, is the last. */
    if (reread && last->paranoia)
        return SECURE_DONE;
    /* The drive says it erred: plain reads will not do. */
    if (reread && !secure_counts(last))
        return SECURE_FALLBACK;
    /* The read that may be kept is of the algorithm's kind: paranoia's
     * for paranoia (a plain first read only agrees with it). */
    if (reread || last->paranoia) {
        if (secure_agreeing(reads, count, last->crc32) >= passes)
            return SECURE_DONE;
    }
    if (count >= secure_max_reads(passes) || count >= MADRIP_RIP_MAX_READS - 1)
        return reread ? SECURE_FALLBACK : SECURE_GIVE_UP;
    return SECURE_AGAIN;
}

bool secure_spacer(const madrip_toc *toc, int n, int32_t since, int32_t *start,
                   int32_t *length)
{
    *start = *length = 0;
    if (since >= SECURE_SPACING)
        return false;
    int32_t want = SECURE_SPACING - since;
    /* The disc's audio: from its first audio track to the end of its
     * last, in the first session. */
    int32_t first = -1, end = -1, t_start = 0, t_end = 0;
    for (int i = 0; i < toc->track_count; i++) {
        const madrip_track *t = &toc->tracks[i];
        if (!t->audio) {
            if (first >= 0)
                break;
            continue;
        }
        if (first < 0)
            first = t->start;
        end = t->start + t->length;
        if (t->number == n) {
            t_start = t->start;
            t_end = t->start + t->length;
        }
    }
    if (first < 0)
        return false;
    /* Before the track, or after it: the side with more, and on it the
     * stretch farthest from the track. */
    int32_t before = t_start - first, after = end - t_end;
    if (before <= 0 && after <= 0)
        return false;
    if (after >= before) {
        *length = after < want ? after : want;
        *start = end - *length;
    } else {
        *length = before < want ? before : want;
        *start = first;
    }
    return true;
}
