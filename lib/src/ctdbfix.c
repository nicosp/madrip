/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Repairing a rip from the CTDB's data, as CUETools does (its
 * CUETools.AccurateRip/CDRepair.cs and AccurateRip.cs, in
 * github.com/gchudov/cuetools.net, describe the data; the decoding here
 * is the textbook one).
 *
 * The disc's audio, from the first audio track's start to the audio's
 * end, is W 16-bit words r[0..W), little-endian, left then right.  Its
 * window is [stride, W - laststride), stride = 11760 words (10 sectors),
 * laststride = stride + W % stride: stridecount = W / stride - 2 rows of
 * stride words.  Column y is the code word
 *
 *   D_y(z) = sum_k r[(k + 1) stride + y] z^(n - 1 - k),  n = stridecount,
 *
 * of GF(2^16) symbols (x^16 + x^12 + x^3 + x + 1, alpha = 2).  For each
 * column an entry keeps its syndromes S_y[x] = D_y(alpha^x), x < npar
 * (8 or 16), in a file of npar * stride little-endian words,
 * S_y[x] at x * stride + y.  The rip's syndromes XOR the entry's are an
 * error pattern's: up to npar / 2 words of each column, found with
 * Berlekamp-Massey, Chien's search and Forney's formula.  The entry's CRC
 * of the window, zlib's CRC-32, then says whether the fixed rip is the
 * entry's.
 *
 * The rip and the entry may be offset by up to 5879 samples, as other
 * pressings and drives are: the rip's syndromes and CRC are found at
 * any offset from those it was read with, and the edges, without
 * reading it again.
 */

#include <stdlib.h>
#include <string.h>

#include "compat.h"
#include "ctdbfix.h"
#include "internal.h"

#define STRIDE CTDBFIX_STRIDE
#define NPAR CTDBFIX_NPAR
#define GF_MAX 65535

/* ------------------------------------------------------------------ */
/* GF(2^16)                                                            */
/* ------------------------------------------------------------------ */

static uint16_t gf_exp[2 * GF_MAX];
static uint16_t gf_log[GF_MAX + 1];
/* The RS encoder's generator, prod (x + alpha^k), k < NPAR: g[i] the
 * coefficient of x^(NPAR - 1 - i), and g's products with a word's bytes:
 * enc[0][b][i] = b g[i], enc[1][b][i] = (b << 8) g[i]. */
static uint16_t enc[2][256][NPAR];
/* x^(2^n) mod CRC-32's polynomial, for zlib's crc32_combine. */
static uint32_t x2n[32];

static uint16_t gf_mul(unsigned a, unsigned b)
{
    return a && b ? gf_exp[gf_log[a] + gf_log[b]] : 0;
}

/* a alpha^e, 0 <= e < GF_MAX. */
static uint16_t gf_mul_exp(unsigned a, unsigned e)
{
    return a ? gf_exp[gf_log[a] + e] : 0;
}

/* a alpha^-e, 0 <= e < GF_MAX. */
static uint16_t gf_div_exp(unsigned a, unsigned e)
{
    return a ? gf_exp[gf_log[a] + GF_MAX - e] : 0;
}

static uint16_t gf_div(unsigned a, unsigned b)
{
    return a ? gf_exp[gf_log[a] + GF_MAX - gf_log[b]] : 0;
}

#define CRC_POLY 0xEDB88320u

/* a b mod CRC-32's polynomial, reflected (zlib's multmodp). */
static uint32_t multmodp(uint32_t a, uint32_t b)
{
    uint32_t m = 1u << 31, p = 0;
    for (;;) {
        if (a & m) {
            p ^= b;
            if ((a & (m - 1)) == 0)
                break;
        }
        m >>= 1;
        b = b & 1 ? (b >> 1) ^ CRC_POLY : b >> 1;
    }
    return p;
}

static void tables(void)
{
    unsigned d = 1;
    for (unsigned i = 0; i < GF_MAX; i++) {
        gf_exp[i] = gf_exp[GF_MAX + i] = (uint16_t)d;
        gf_log[d] = (uint16_t)i;
        d <<= 1;
        if (d & 0x10000)
            d = (d ^ 0x1100B) & 0xFFFF;
    }
    /* c[j]: the coefficient of x^j of prod (x + alpha^k). */
    uint16_t c[NPAR + 1] = {1};
    for (unsigned k = 0; k < NPAR; k++) {
        for (unsigned j = k + 1; j > 0; j--)
            c[j] = (uint16_t)(c[j - 1] ^ gf_mul(c[j], gf_exp[k]));
        c[0] = gf_mul(c[0], gf_exp[k]);
    }
    for (unsigned b = 0; b < 256; b++)
        for (unsigned i = 0; i < NPAR; i++) {
            enc[0][b][i] = gf_mul(b, c[NPAR - 1 - i]);
            enc[1][b][i] = gf_mul(b << 8, c[NPAR - 1 - i]);
        }
    uint32_t p = 1u << 30; /* x^1 */
    x2n[0] = p;
    for (int n = 1; n < 32; n++)
        x2n[n] = p = multmodp(p, p);
}

static madrip_once tables_once = MADRIP_ONCE_INIT;

/* @crc as if @bytes zero bytes followed: crc x^(8 bytes). */
static uint32_t crc_shift(uint32_t crc, uint64_t bytes)
{
    uint32_t p = 1u << 31; /* x^0 */
    for (unsigned k = 3; bytes; bytes >>= 1, k++)
        if (bytes & 1)
            p = multmodp(x2n[k & 31], p);
    return multmodp(p, crc);
}

/* zlib's crc32_combine: the CRC of A then B from theirs. */
static uint32_t crc_combine(uint32_t a, uint32_t b, uint64_t b_bytes)
{
    return crc_shift(a, b_bytes) ^ b;
}

/* ------------------------------------------------------------------ */
/* Reading the disc                                                    */
/* ------------------------------------------------------------------ */

struct ctdbfix {
    uint64_t words, pos;
    uint32_t laststride, stridecount;
    uint32_t column;          /* the next window word's */
    /* While reading, each column's encoder state; once read, its
     * syndromes: [column][x]. */
    uint16_t (*syn)[NPAR];
    bool done;
    uint16_t *leadin;         /* r[0 .. 2 stride) */
    uint16_t *ring;           /* the last ring_size words read */
    uint32_t ring_size;       /* stride + laststride */
    /* The CRC of the window's middle, r[2 stride, W - laststride -
     * stride): every offset's window holds it. */
    uint32_t crc_middle;
};

ctdbfix *ctdbfix_new(uint64_t words)
{
    madrip_call_once(&tables_once, tables);
    if (words / STRIDE < 2 + 3 || words / STRIDE - 2 > GF_MAX - NPAR - 1)
        return NULL;
    ctdbfix *f = calloc(1, sizeof(*f));
    if (!f)
        return NULL;
    f->words = words;
    f->laststride = (uint32_t)(STRIDE + words % STRIDE);
    f->stridecount = (uint32_t)(words / STRIDE - 2);
    f->ring_size = STRIDE + f->laststride;
    f->syn = calloc(STRIDE, sizeof(*f->syn));
    f->leadin = calloc(2 * STRIDE, sizeof(*f->leadin));
    f->ring = calloc(f->ring_size, sizeof(*f->ring));
    if (!f->syn || !f->leadin || !f->ring) {
        ctdbfix_free(f);
        return NULL;
    }
    return f;
}

void ctdbfix_free(ctdbfix *f)
{
    if (!f)
        return;
    free(f->syn);
    free(f->leadin);
    free(f->ring);
    free(f);
}

uint64_t ctdbfix_words(const ctdbfix *f)
{
    return f->words;
}

uint32_t ctdbfix_stridecount(const ctdbfix *f)
{
    return f->stridecount;
}

/* Each column's encoder state, its parity P[j] (the coefficient of
 * x^(NPAR - 1 - j)), to its syndromes: D(x) x^NPAR + P(x) is a code word,
 * zero at alpha^x, so D(alpha^x) = sum_j P[j] alpha^(-(1 + j) x). */
static void finish(ctdbfix *f)
{
    for (uint32_t y = 0; y < STRIDE; y++) {
        uint16_t p[NPAR], s[NPAR] = {0};
        memcpy(p, f->syn[y], sizeof(p));
        for (unsigned x = 0; x < NPAR; x++)
            for (unsigned j = 0; j < NPAR; j++)
                s[x] ^= gf_div_exp(p[j], (1 + j) * x);
        memcpy(f->syn[y], s, sizeof(s));
    }
    f->done = true;
}

void ctdbfix_feed(ctdbfix *f, const int16_t *samples, size_t frames)
{
    const uint64_t window_end = f->words - f->laststride;
    const uint64_t middle_end = window_end - STRIDE;
    unsigned char bytes[2 * 512];
    size_t nb = 0;
    for (size_t i = 0; i < frames * 2 && f->pos < f->words; i++) {
        uint64_t w = f->pos++;
        unsigned d = (uint16_t)samples[i];
        if (w < 2 * STRIDE)
            f->leadin[w] = (uint16_t)d;
        f->ring[w % f->ring_size] = (uint16_t)d;
        if (w >= STRIDE && w < window_end) {
            /* The column's RS encoder, a byte's products at a time. */
            uint16_t *r = f->syn[f->column];
            unsigned ib = r[0] ^ d;
            const uint16_t *lo = enc[0][ib & 0xFF], *hi = enc[1][ib >> 8];
            for (unsigned j = 0; j < NPAR - 1; j++)
                r[j] = (uint16_t)(r[j + 1] ^ lo[j] ^ hi[j]);
            r[NPAR - 1] = (uint16_t)(lo[NPAR - 1] ^ hi[NPAR - 1]);
            if (++f->column == STRIDE)
                f->column = 0;
        }
        if (w >= 2 * STRIDE && w < middle_end) {
            bytes[nb++] = (unsigned char)d;
            bytes[nb++] = (unsigned char)(d >> 8);
            if (nb == sizeof(bytes)) {
                f->crc_middle = madrip_crc32(f->crc_middle, bytes, nb);
                nb = 0;
            }
        }
    }
    if (nb)
        f->crc_middle = madrip_crc32(f->crc_middle, bytes, nb);
    if (f->pos == f->words && !f->done)
        finish(f);
}

/* r[w] for the last stride + laststride words. */
static unsigned tail_word(const ctdbfix *f, uint64_t w)
{
    return f->ring[w % f->ring_size];
}

/* r[W - 1 - j], CUETools' leadout[j]. */
static unsigned leadout(const ctdbfix *f, uint32_t j)
{
    return tail_word(f, f->words - 1 - j);
}

static uint32_t crc_words(uint32_t crc, const ctdbfix *f, uint64_t from,
                          uint64_t to, bool from_leadin)
{
    unsigned char b[2];
    for (uint64_t w = from; w < to; w++) {
        unsigned d = from_leadin ? f->leadin[w] : tail_word(f, w);
        b[0] = (unsigned char)d;
        b[1] = (unsigned char)(d >> 8);
        crc = madrip_crc32(crc, b, 2);
    }
    return crc;
}

bool ctdbfix_crc(const ctdbfix *f, int32_t offset, uint32_t *crc)
{
    if (!f->done || offset > CTDBFIX_MAX_OFFSET ||
        offset < -CTDBFIX_MAX_OFFSET)
        return false;
    int64_t o2 = 2 * (int64_t)offset;
    uint64_t window_end = f->words - f->laststride;
    uint64_t middle_end = window_end - STRIDE;
    /* [stride + 2o, 2 stride), the middle, [middle_end, window_end + 2o). */
    uint32_t head = crc_words(0, f, (uint64_t)(STRIDE + o2), 2 * STRIDE,
                              true);
    uint32_t tail = crc_words(0, f, middle_end,
                              (uint64_t)((int64_t)window_end + o2), false);
    uint64_t middle_bytes = 2 * (middle_end - 2 * STRIDE);
    uint64_t tail_bytes = 2 * (uint64_t)((int64_t)STRIDE + o2);
    *crc = crc_combine(crc_combine(head, f->crc_middle, middle_bytes), tail,
                       tail_bytes);
    return true;
}

void ctdbfix_syndromes(const ctdbfix *f, int32_t offset, int column,
                       int npar, uint16_t *out)
{
    const int32_t o2 = 2 * offset;
    const uint32_t n = f->stridecount;
    int32_t part = (column + o2) % STRIDE;
    if (part < 0)
        part += STRIDE;
    for (int x = 0; x < npar; x++) {
        unsigned s = f->syn[part][x];
        unsigned nx = (unsigned)(((uint64_t)x * n) % GF_MAX);
        if (part < o2) {
            /* The column starts a row later: its first symbol goes, the
             * row after the window's last comes in. */
            s = gf_mul_exp(s, (unsigned)x) ^
                leadout(f, f->laststride - (uint32_t)part - 1) ^
                gf_mul_exp(f->leadin[STRIDE + part], nx);
        }
        if (part >= STRIDE + o2) {
            /* A row earlier: its last symbol goes, the row before the
             * window's first comes in. */
            s ^= leadout(f, f->laststride + STRIDE - (uint32_t)part - 1) ^
                 gf_mul_exp(f->leadin[part], nx);
            s = gf_div_exp(s, (unsigned)x);
        }
        out[x] = (uint16_t)s;
    }
}

/* ------------------------------------------------------------------ */
/* Decoding                                                            */
/* ------------------------------------------------------------------ */

/* Berlekamp-Massey: the error locator sigma(z) = prod (1 - X_j z) of the
 * @npar syndromes @s (sigma[0..npar/2]); its degree, the errors, or -1
 * if there are more than npar / 2. */
static int locator(const uint16_t *s, int npar, uint16_t *sigma)
{
    uint16_t c[NPAR + 1] = {1}, b[NPAR + 1] = {1}, t[NPAR + 1];
    int l = 0, m = 1;
    unsigned bd = 1;
    for (int k = 0; k < npar; k++) {
        unsigned d = s[k];
        for (int i = 1; i <= l; i++)
            d ^= gf_mul(c[i], s[k - i]);
        if (!d) {
            m++;
            continue;
        }
        unsigned q = gf_div(d, bd);
        if (2 * l <= k) {
            memcpy(t, c, sizeof(t));
            for (int i = 0; i + m <= npar; i++)
                c[i + m] ^= gf_mul(q, b[i]);
            l = k + 1 - l;
            memcpy(b, t, sizeof(b));
            bd = d;
            m = 1;
        } else {
            for (int i = 0; i + m <= npar; i++)
                c[i + m] ^= gf_mul(q, b[i]);
            m++;
        }
    }
    if (2 * l > npar || !c[l])
        return -1;
    for (int i = l + 1; i <= npar; i++)
        if (c[i])
            return -1;
    memcpy(sigma, c, (size_t)(npar / 2 + 1) * sizeof(*sigma));
    return l;
}

/* Chien's search: the @nu roots alpha^-i, i < @n, of @sigma, as their
 * exponents i (the errors' degrees in the column); false unless there
 * are exactly @nu. */
static bool roots(const uint16_t *sigma, int nu, uint32_t n, uint32_t *at)
{
    uint16_t term[NPAR / 2 + 1];
    memcpy(term, sigma, (size_t)(nu + 1) * sizeof(*term));
    int found = 0;
    for (uint32_t i = 0; i < n; i++) {
        /* term[j] = sigma_j alpha^(-i j) */
        unsigned v = 0;
        for (int j = 0; j <= nu; j++)
            v ^= term[j];
        if (!v) {
            if (found == nu)
                return false;
            at[found++] = i;
        }
        for (int j = 1; j <= nu; j++)
            term[j] = gf_div_exp(term[j], (unsigned)j);
    }
    return found == nu;
}

/* Forney's formula, the first syndrome alpha^0: the error at X = alpha^i
 * is X Omega(X^-1) / sigma'(X^-1), Omega = S sigma mod z^npar. */
static unsigned error_value(const uint16_t *s, int npar,
                            const uint16_t *sigma, int nu, uint32_t i)
{
    uint16_t omega[NPAR] = {0};
    for (int a = 0; a < npar; a++)
        for (int b = 0; b <= nu && a + b < npar; b++)
            omega[a + b] ^= gf_mul(s[a], sigma[b]);
    unsigned zi = (GF_MAX - i % GF_MAX) % GF_MAX; /* log of X^-1 */
    unsigned ov = 0, dv = 0;
    for (int j = 0; j < npar; j++)
        ov ^= gf_mul_exp(omega[j], (unsigned)(((uint64_t)zi * (unsigned)j) %
                                              GF_MAX));
    /* sigma'(z) = sum over odd j of sigma_j z^(j - 1). */
    for (int j = 1; j <= nu; j += 2)
        dv ^= gf_mul_exp(sigma[j], (unsigned)(((uint64_t)zi *
                                                (unsigned)(j - 1)) %
                                               GF_MAX));
    if (!dv)
        return 0;
    return gf_mul_exp(gf_div(ov, dv), i % GF_MAX);
}

/* The errors of one column's syndromes @s: their degrees in it and
 * values; how many, or -1 if they cannot be corrected. */
static int column_errors(const uint16_t *s, int npar, uint32_t n,
                         uint32_t *at, uint16_t *value)
{
    uint16_t sigma[NPAR / 2 + 1];
    int nu = locator(s, npar, sigma);
    if (nu <= 0 || !roots(sigma, nu, n, at))
        return -1;
    for (int j = 0; j < nu; j++) {
        value[j] = (uint16_t)error_value(s, npar, sigma, nu, at[j]);
        if (!value[j])
            return -1;
    }
    return nu;
}

bool ctdbfix_find_offset(const ctdbfix *f, const uint16_t *syndromes0,
                         int npar, uint32_t crc, int32_t *offset,
                         bool *exact)
{
    if (!f->done || npar < 2 || npar > NPAR)
        return false;
    int best_errors = npar / 2;
    int32_t best = 0;
    for (int32_t a = -CTDBFIX_MAX_OFFSET; a <= CTDBFIX_MAX_OFFSET; a++) {
        uint16_t s[NPAR];
        ctdbfix_syndromes(f, -a, 0, npar, s);
        bool zero = true;
        for (int x = 0; x < npar; x++)
            zero &= !(s[x] ^= syndromes0[x]);
        if (zero) {
            uint32_t at_crc;
            *offset = a;
            *exact = ctdbfix_crc(f, -a, &at_crc) && at_crc == crc;
            return true;
        }
        uint32_t at[NPAR / 2];
        uint16_t value[NPAR / 2];
        int e = column_errors(s, npar, f->stridecount, at, value);
        if (e > 0 && e < best_errors) {
            best_errors = e;
            best = a;
        }
    }
    if (best_errors >= npar / 2)
        return false;
    *offset = best;
    *exact = false;
    return true;
}

static int fix_order(const void *a, const void *b)
{
    uint64_t x = ((const ctdbfix_fix *)a)->word;
    uint64_t y = ((const ctdbfix_fix *)b)->word;
    return x < y ? -1 : x > y;
}

bool ctdbfix_decode(const ctdbfix *f, const uint16_t *syndromes, int npar,
                    uint32_t crc, int32_t offset, ctdbfix_fix **fixes,
                    size_t *count)
{
    *fixes = NULL;
    *count = 0;
    uint32_t rip_crc;
    if (!f->done || npar < 2 || npar > NPAR ||
        !ctdbfix_crc(f, -offset, &rip_crc))
        return false;
    const uint32_t n = f->stridecount;
    const uint64_t window_bytes = 2 * (uint64_t)n * STRIDE;
    ctdbfix_fix *list = NULL;
    size_t used = 0, room = 0;
    for (int y = 0; y < STRIDE; y++) {
        uint16_t s[NPAR];
        ctdbfix_syndromes(f, -offset, y, npar, s);
        bool zero = true;
        for (int x = 0; x < npar; x++)
            zero &= !(s[x] ^= syndromes[(size_t)x * STRIDE + (size_t)y]);
        if (zero)
            continue;
        uint32_t at[NPAR / 2];
        uint16_t value[NPAR / 2];
        int e = column_errors(s, npar, n, at, value);
        if (e < 0)
            goto fail;
        if (used + (size_t)e > room) {
            room = room ? 2 * room : 1024;
            ctdbfix_fix *grown = realloc(list, room * sizeof(*list));
            if (!grown)
                goto fail;
            list = grown;
        }
        for (int j = 0; j < e; j++) {
            /* Degree at[j] is row k = n - 1 - at[j] of the column; in
             * the window, word k stride + y; in the rip, from its start,
             * stride + that - 2 offset. */
            uint64_t pos = (uint64_t)(n - 1 - at[j]) * STRIDE + (uint64_t)y;
            unsigned char b[2] = {(unsigned char)value[j],
                                  (unsigned char)(value[j] >> 8)};
            static const unsigned char zero2[2] = {0, 0};
            /* CRC-32 is linear: the change's own, moved to its place. */
            uint32_t diff = madrip_crc32(0, b, 2) ^ madrip_crc32(0, zero2, 2);
            rip_crc ^= crc_shift(diff, window_bytes - 2 * pos - 2);
            list[used].word = (uint64_t)((int64_t)(STRIDE + pos) -
                                         2 * (int64_t)offset);
            list[used++].mask = value[j];
        }
    }
    if (rip_crc != crc)
        goto fail;
    if (used)
        qsort(list, used, sizeof(*list), fix_order);
    *fixes = list;
    *count = used;
    return true;

fail:
    free(list);
    return false;
}
