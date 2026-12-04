/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ALAC (Apple Lossless), madrip's own, for CD audio: 16-bit stereo.
 *
 * The format is Apple's, published with its reference code in 2011: a
 * frame of up to 4096 samples, each channel pair mixed (u a weighted mean
 * of left and right, v their difference), each of u and v run through an
 * adaptive predictor whose coefficients start from the frame's header and
 * change after every sample, and the residues written with an adaptive
 * Golomb code, runs of zeros counted.  A frame that does not compress is
 * written as it is.  The encoder chooses as Apple's does: the mix tried
 * on an eighth of the frame, predictors of order 4 and 8 tried on less,
 * their coefficients carried from frame to frame.
 *
 * Arithmetic is Apple's, with its wrapping made unsigned, so that the
 * sanitizers see none, and damaged frames read as damaged, not as
 * anything worse.
 */

#include <string.h>

#include "alac.h"

/* The stream's parameters, Apple's defaults, which every encoder uses. */
enum {
    PB0 = 40,  /* how fast the coder's mean follows */
    MB0 = 10,  /* the mean it starts at */
    KB0 = 14,  /* the largest Golomb parameter */
    MAX_RUN = 255,
    DENSHIFT = 9, /* the predictors' coefficients' fixed point */
    MIX_BITS = 2,
    MAX_MIX_RES = 4,
    MAX_PREFIX = 9, /* a code with this many ones is an escape */
};

enum { ID_SCE, ID_CPE, ID_CCE, ID_LFE, ID_DSE, ID_PCE, ID_FIL, ID_END };

/* --------------------------------------------------------------------- */
/* Bits                                                                  */

static unsigned clz32(uint32_t v)
{
    unsigned n = 0;
    if (!v)
        return 32;
    while (!(v & 0x80000000u)) {
        v <<= 1;
        n++;
    }
    return n;
}

/* @v's low @bits bits, sign-extended. */
static int32_t sext(uint32_t v, unsigned bits)
{
    unsigned s = 32 - bits;
    return (int32_t)(v << s) >> s;
}

static int sign_of(int32_t v)
{
    return (v > 0) - (v < 0);
}

typedef struct bitw {
    unsigned char *buf; /* NULL: count only */
    size_t cap;         /* in bytes */
    size_t bits;
    bool over;
} bitw;

static void put(bitw *w, uint32_t v, unsigned n)
{
    size_t pos = w->bits;
    w->bits += n;
    if (!w->buf || !n)
        return;
    if ((w->bits + 7) / 8 > w->cap) {
        w->over = true;
        return;
    }
    if (n < 32)
        v &= (1u << n) - 1;
    while (n) {
        size_t byte = pos >> 3;
        unsigned off = pos & 7, room = 8 - off;
        unsigned take = n < room ? n : room;
        unsigned chunk = (v >> (n - take)) & ((1u << take) - 1);
        if (!off)
            w->buf[byte] = 0;
        w->buf[byte] |= (unsigned char)(chunk << (room - take));
        pos += take;
        n -= take;
    }
}

/* Back to @bits, what was written after it gone. */
static void rewind_to(bitw *w, size_t bits)
{
    w->bits = bits;
    w->over = false;
    if (w->buf && (bits & 7))
        w->buf[bits >> 3] &= (unsigned char)(0xff00u >> (bits & 7));
}

typedef struct bitr {
    const unsigned char *p;
    size_t n; /* bytes */
    size_t pos; /* bits */
} bitr;

/* The next @k bits (0 to 32), zeros past the end. */
static uint32_t peek(const bitr *r, unsigned k)
{
    uint64_t v = 0;
    size_t byte = r->pos >> 3;
    for (size_t i = 0; i < 5; i++)
        v = (v << 8) | (byte + i < r->n ? r->p[byte + i] : 0);
    v <<= 24 + (r->pos & 7);
    return k ? (uint32_t)(v >> (64 - k)) : 0;
}

static uint32_t get(bitr *r, unsigned k)
{
    uint32_t v = peek(r, k);
    r->pos += k;
    return v;
}

static bool past_end(const bitr *r)
{
    return r->pos > r->n * 8;
}

/* --------------------------------------------------------------------- */
/* The adaptive Golomb code                                              */

/* @v with parameter @k (m = 2^k - 1): q ones, a zero, and the rest in k
 * bits (k - 1 if it is 0); from MAX_PREFIX ones on, an escape: the ones,
 * then @v in @escape_bits bits. */
static void put_code(bitw *w, uint32_t v, uint32_t m, unsigned k,
                     unsigned escape_bits)
{
    uint32_t q = v / m;
    if (q >= MAX_PREFIX) {
        put(w, (1u << MAX_PREFIX) - 1, MAX_PREFIX);
        put(w, v, escape_bits);
        return;
    }
    put(w, ((1u << q) - 1) << 1, q + 1);
    if (k != 1) {
        uint32_t rest = v - q * m;
        if (rest)
            put(w, rest + 1, k);
        else
            put(w, 0, k - 1);
    }
}

static uint32_t get_code(bitr *r, uint32_t m, unsigned k, unsigned escape_bits)
{
    unsigned pre = clz32(~peek(r, 32));
    if (pre >= MAX_PREFIX) {
        r->pos += MAX_PREFIX;
        return get(r, escape_bits);
    }
    r->pos += pre + 1;
    if (k == 1)
        return pre * m;
    uint32_t v = peek(r, k);
    if (v >= 2) {
        r->pos += k;
        return pre * m + v - 1;
    }
    r->pos += k - 1;
    return pre * m;
}

/* The Golomb parameter for the running mean @mb. */
static unsigned param(uint32_t mb, unsigned kb)
{
    unsigned k = 31 - clz32((mb >> 9) + 3);
    return k < kb ? k : kb;
}

/* The parameter for a run of zeros' length, the mean @mb under 128; 0
 * if it is out of range (a damaged stream's). */
static unsigned zero_param(uint32_t mb)
{
    uint32_t k = clz32(mb) - 24 + ((mb + 16) >> 6);
    return k >= 1 && k <= 16 ? k : 0;
}

/* @n residues @pc, each fitting @bits bits, coded. */
static void ag_encode(bitw *w, const int32_t *pc, uint32_t n, unsigned bits)
{
    const uint32_t pb = PB0, kb = KB0, wb = (1u << KB0) - 1;
    uint32_t mb = MB0, zmode = 0, c = 0;
    while (c < n) {
        unsigned k = param(mb, kb);
        int32_t d = pc[c++];
        uint32_t folded =
            d < 0 ? ((uint32_t)-(int64_t)d << 1) - 1 : (uint32_t)d << 1;
        uint32_t v = folded - zmode; /* after a run, never 0 */
        put_code(w, v, (1u << k) - 1, k, bits);
        mb = pb * (v + zmode) + mb - ((pb * mb) >> 9);
        if (v > 0xffff)
            mb = 0xffff;
        zmode = 0;
        if ((mb << 2) < 512 && c < n) {
            uint32_t run = 0;
            zmode = 1;
            while (c < n && pc[c] == 0) {
                c++;
                if (++run >= 65535) {
                    zmode = 0;
                    break;
                }
            }
            unsigned kz = zero_param(mb); /* mb is from 1 to 127 here */
            put_code(w, run, ((1u << kz) - 1) & wb, kz, 16);
            mb = 0;
        }
    }
}

static bool ag_decode(bitr *r, int32_t *pc, uint32_t n, unsigned bits,
                      uint32_t pb, uint32_t mb0, unsigned kb)
{
    const uint32_t wb = (1u << kb) - 1;
    uint32_t mb = mb0, zmode = 0, c = 0;
    while (c < n) {
        if (r->pos >= r->n * 8)
            return false;
        unsigned k = param(mb, kb);
        uint32_t v = get_code(r, (1u << k) - 1, k, bits);
        uint32_t nd = v + zmode;
        pc[c++] = (int32_t)(nd & 1 ? 0u - ((nd >> 1) + 1) : nd >> 1);
        mb = pb * nd + mb - ((pb * mb) >> 9);
        if (v > 0xffff)
            mb = 0xffff;
        zmode = 0;
        if ((mb << 2) < 512 && c < n) {
            unsigned kz = zero_param(mb);
            if (!kz)
                return false;
            uint32_t run = get_code(r, ((1u << kz) - 1) & wb, kz, 16);
            if (run > n - c)
                return false;
            memset(pc + c, 0, run * sizeof(*pc));
            c += run;
            zmode = run < 65535;
            mb = 0;
        }
    }
    return !past_end(r);
}

/* --------------------------------------------------------------------- */
/* The adaptive predictor                                                */

/* Its coefficients after one sample, whose residue was @del: nudged
 * towards what would have predicted it, the nearest first, until what
 * is left of the residue changes sign. */
static void adapt(int16_t *coefs, unsigned order, const int32_t *last,
                  int32_t top, int32_t del, unsigned denshift)
{
    int64_t rest = del;
    if (del > 0) {
        for (int k = (int)order - 1; k >= 0; k--) {
            int32_t dd = top - last[-k];
            int sgn = sign_of(dd);
            coefs[k] = (int16_t)(coefs[k] - sgn);
            rest -= ((int64_t)order - k) * ((sgn * dd) >> denshift);
            if (rest <= 0)
                break;
        }
    } else if (del < 0) {
        for (int k = (int)order - 1; k >= 0; k--) {
            int32_t dd = top - last[-k];
            int sgn = sign_of(dd);
            coefs[k] = (int16_t)(coefs[k] + sgn);
            rest -= ((int64_t)order - k) * ((-sgn * dd) >> denshift);
            if (rest >= 0)
                break;
        }
    }
}

/* The prediction from the @order samples before @last's (inclusive),
 * relative to @top, the one before them. */
static int32_t prediction(const int16_t *coefs, unsigned order,
                          const int32_t *last, int32_t top, unsigned denshift)
{
    uint32_t sum = 0;
    for (unsigned k = 0; k < order; k++)
        sum += (uint32_t)coefs[k] * (uint32_t)(last[-(int)k] - top);
    uint32_t half = denshift ? 1u << (denshift - 1) : 0;
    return (int32_t)(sum + half) >> denshift;
}

/* @n samples @in, of @bits bits, to residues @pc. */
static void predict(const int32_t *in, int32_t *pc, uint32_t n, int16_t *coefs,
                    unsigned order, unsigned bits)
{
    if (!n)
        return;
    pc[0] = in[0];
    uint32_t j = 1;
    for (; j <= order && j < n; j++)
        pc[j] = sext((uint32_t)in[j] - (uint32_t)in[j - 1], bits);
    for (; j < n; j++) {
        const int32_t *last = in + j - 1;
        int32_t top = in[j - order - 1];
        int32_t p = prediction(coefs, order, last, top, DENSHIFT);
        int32_t del = sext((uint32_t)in[j] - (uint32_t)top - (uint32_t)p, bits);
        pc[j] = del;
        adapt(coefs, order, last, top, del, DENSHIFT);
    }
}

/* Its inverse: residues @pc to @n samples @out (which may be @pc where
 * @order is 31, a plain first difference). */
static void unpredict(const int32_t *pc, int32_t *out, uint32_t n,
                      int16_t *coefs, unsigned order, unsigned bits,
                      unsigned denshift)
{
    if (!n)
        return;
    out[0] = pc[0];
    if (order == 0) {
        if (out != pc)
            memcpy(out + 1, pc + 1, (n - 1) * sizeof(*out));
        return;
    }
    uint32_t j = 1;
    uint32_t warm = order == 31 ? n - 1 : order;
    for (; j <= warm && j < n; j++)
        out[j] = sext((uint32_t)pc[j] + (uint32_t)out[j - 1], bits);
    for (; j < n; j++) {
        const int32_t *last = out + j - 1;
        int32_t top = out[j - order - 1];
        int32_t p = prediction(coefs, order, last, top, denshift);
        int32_t del = pc[j];
        out[j] = sext((uint32_t)del + (uint32_t)top + (uint32_t)p, bits);
        adapt(coefs, order, last, top, del, denshift);
    }
}

/* --------------------------------------------------------------------- */
/* Mixing                                                                */

static void mix(const int16_t *in, int32_t *u, int32_t *v, uint32_t n, int bits,
                int res)
{
    for (uint32_t j = 0; j < n; j++) {
        int32_t l = in[2 * j], r = in[2 * j + 1];
        if (res) {
            u[j] = (res * l + ((1 << bits) - res) * r) >> bits;
            v[j] = l - r;
        } else {
            u[j] = l;
            v[j] = r;
        }
    }
}

static bool unmix(const int32_t *u, const int32_t *v, int16_t *out, uint32_t n,
                  unsigned bits, int res)
{
    if (res && bits > 30)
        return false;
    for (uint32_t j = 0; j < n; j++) {
        int32_t l = u[j], r = v[j];
        if (res) {
            l = u[j] + v[j] - ((res * v[j]) >> bits);
            r = l - v[j];
        }
        out[2 * j] = (int16_t)l;
        out[2 * j + 1] = (int16_t)r;
    }
    return true;
}

/* --------------------------------------------------------------------- */
/* The cookie                                                            */

static void be32(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)(v >> 24);
    p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);
    p[3] = (unsigned char)v;
}

static uint32_t rd32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 |
           p[3];
}

void alac_cookie(unsigned char out[ALAC_COOKIE_SIZE], uint32_t max_frame_bytes,
                 uint32_t avg_bit_rate)
{
    be32(out, ALAC_FRAME);
    out[4] = 0; /* compatible version */
    out[5] = 16;
    out[6] = PB0;
    out[7] = MB0;
    out[8] = KB0;
    out[9] = 2;
    out[10] = MAX_RUN >> 8;
    out[11] = MAX_RUN & 0xff;
    be32(out + 12, max_frame_bytes);
    be32(out + 16, avg_bit_rate);
    be32(out + 20, 44100);
}

bool alac_cookie_parse(const unsigned char *p, size_t n, alac_config *c)
{
    if (n < ALAC_COOKIE_SIZE || p[4] != 0)
        return false;
    c->frame_length = rd32(p);
    c->bit_depth = p[5];
    c->pb = p[6];
    c->mb = p[7];
    c->kb = p[8];
    c->channels = p[9];
    return c->frame_length >= 1 && c->frame_length <= ALAC_MAX_FRAME_LENGTH &&
           c->kb >= 1 && c->kb <= 16 && c->bit_depth == 16 && c->channels == 2;
}

/* --------------------------------------------------------------------- */
/* Frames                                                                */

void alac_encoder_init(alac_encoder *e)
{
    memset(e, 0, sizeof(*e));
    for (int ch = 0; ch < 2; ch++) {
        for (int o = 0; o < 2; o++) {
            int16_t *c = e->coefs[ch][o];
            /* Apple's start: 38/16, -29/16, -2/16. */
            c[0] = (int16_t)((38 << DENSHIFT) >> 4);
            c[1] = (int16_t)((-29 * (1 << DENSHIFT)) / 16);
            c[2] = (int16_t)((-2 * (1 << DENSHIFT)) / 16);
        }
    }
}

/* The bits the residues of @n samples @in would take with the predictor
 * of @order, its coefficients @coefs (adapted as it runs). */
static size_t trial(alac_encoder *e, const int32_t *in, uint32_t n,
                    int16_t *coefs, unsigned order)
{
    bitw count = {0};
    predict(in, e->pc, n, coefs, order, 17);
    ag_encode(&count, e->pc, n, 17);
    return count.bits;
}

size_t alac_encode_frame(alac_encoder *e, const int16_t *s, size_t frames,
                         unsigned char *out)
{
    uint32_t n = (uint32_t)frames;
    bool partial = n != ALAC_FRAME;
    bitw w = {out, ALAC_MAX_FRAME_BYTES, 0, false};
    put(&w, ID_CPE, 3);
    put(&w, 0, 4);
    size_t start = w.bits;

    /* The mix: the one whose eighth of the frame takes fewest bits. */
    uint32_t part = n / 8;
    int res = e->mix_res;
    size_t best = SIZE_MAX;
    for (int r = 0; r <= MAX_MIX_RES && part; r++) {
        mix(s, e->u, e->v, part, MIX_BITS, r);
        size_t bits = trial(e, e->u, part, e->coefs[0][1], 8) +
                      trial(e, e->v, part, e->coefs[1][1], 8);
        if (bits <= best) {
            best = bits;
            res = r;
        }
    }
    e->mix_res = res;
    mix(s, e->u, e->v, n, MIX_BITS, res);

    /* The predictors' order, 4 or 8, each channel's own: theirs run over
     * a thirty-second of the frame eight times, to settle, then tried
     * on an eighth. */
    unsigned order[2] = {4, 4};
    size_t least[2] = {SIZE_MAX, SIZE_MAX};
    for (unsigned o = 0; o < 2; o++) {
        for (int ch = 0; ch < 2; ch++) {
            const int32_t *in = ch ? e->v : e->u;
            int16_t *coefs = e->coefs[ch][o];
            for (int i = 0; i < 8 && n / 32; i++)
                predict(in, e->pc, n / 32, coefs, 4u * (o + 1), 17);
            size_t bits = part ? trial(e, in, part, coefs, 4u * (o + 1)) * 8 +
                                     16 * 4u * (o + 1)
                               : 0;
            if (bits < least[ch]) {
                least[ch] = bits;
                order[ch] = 4u * (o + 1);
            }
        }
    }

    /* The frame: its header, each channel's predictor (as it is before
     * it adapts to this frame), and the residues. */
    put(&w, 0, 12);
    put(&w, (uint32_t)partial << 3, 4); /* bytes shifted 0, compressed */
    if (partial)
        put(&w, n, 32);
    put(&w, MIX_BITS, 8);
    put(&w, (uint32_t)res, 8);
    for (int ch = 0; ch < 2; ch++) {
        const int16_t *coefs = e->coefs[ch][order[ch] / 4 - 1];
        put(&w, DENSHIFT, 8);        /* mode 0 */
        put(&w, 4u << 5 | order[ch], 8); /* pb factor 4: pb as it is */
        for (unsigned k = 0; k < order[ch]; k++)
            put(&w, (uint16_t)coefs[k], 16);
    }
    for (int ch = 0; ch < 2; ch++) {
        predict(ch ? e->v : e->u, e->pc, n, e->coefs[ch][order[ch] / 4 - 1],
                order[ch], 17);
        ag_encode(&w, e->pc, n, 17);
    }

    /* Larger than the samples as they are: those instead. */
    size_t verbatim = (size_t)n * 32 + (partial ? 32 : 0) + 16;
    if (w.over || w.bits - start >= verbatim) {
        rewind_to(&w, start);
        put(&w, 0, 12);
        put(&w, (uint32_t)partial << 3 | 1, 4);
        if (partial)
            put(&w, n, 32);
        for (uint32_t j = 0; j < 2 * n; j++)
            put(&w, (uint16_t)s[j], 16);
    }
    put(&w, ID_END, 3);
    return (w.bits + 7) / 8;
}

bool alac_decode_frame(alac_decoder *d, const alac_config *c,
                       const unsigned char *in, size_t size, int16_t *out,
                       size_t *frames)
{
    bitr r = {in, size, 0};
    bool done = false;
    *frames = 0;
    for (;;) {
        unsigned tag = get(&r, 3);
        if (past_end(&r))
            return false;
        if (tag == ID_END)
            break;
        if (tag == ID_FIL) {
            unsigned count = get(&r, 4);
            if (count == 15)
                count += get(&r, 8) - 1;
            r.pos += (size_t)count * 8;
            continue;
        }
        if (tag == ID_DSE) {
            get(&r, 4);
            bool align = get(&r, 1);
            unsigned count = get(&r, 8);
            if (count == 255)
                count += get(&r, 8);
            if (align)
                r.pos = (r.pos + 7) & ~(size_t)7;
            r.pos += (size_t)count * 8;
            continue;
        }
        if (tag != ID_CPE || done)
            return false; /* mono, more channels, or two pairs */
        done = true;

        get(&r, 4); /* the element's instance */
        if (get(&r, 12) != 0)
            return false;
        bool partial = get(&r, 1);
        unsigned shifted = get(&r, 2);
        bool verbatim = get(&r, 1);
        uint32_t n = partial ? get(&r, 32) : c->frame_length;
        if (n > c->frame_length)
            return false;
        unsigned mix_bits = 0;
        int mix_res = 0;
        if (!verbatim) {
            if (shifted)
                return false; /* not of 16-bit audio */
            mix_bits = get(&r, 8);
            mix_res = (int8_t)get(&r, 8);
            unsigned mode[2], den[2], pbf[2], num[2];
            for (int ch = 0; ch < 2; ch++) {
                uint32_t h = get(&r, 8);
                mode[ch] = h >> 4;
                den[ch] = h & 15;
                h = get(&r, 8);
                pbf[ch] = h >> 5;
                num[ch] = h & 31;
                for (unsigned k = 0; k < num[ch]; k++)
                    d->coefs[ch][k] = (int16_t)get(&r, 16);
            }
            for (int ch = 0; ch < 2; ch++) {
                int32_t *dst = ch ? d->v : d->u;
                if (!ag_decode(&r, d->pc, n, 17, c->pb * pbf[ch] / 4, c->mb,
                               c->kb))
                    return false;
                if (mode[ch])
                    unpredict(d->pc, d->pc, n, NULL, 31, 17, 0);
                unpredict(d->pc, dst, n, d->coefs[ch], num[ch], 17, den[ch]);
            }
        } else {
            for (uint32_t j = 0; j < n; j++) {
                d->u[j] = sext(get(&r, 16), 16);
                d->v[j] = sext(get(&r, 16), 16);
            }
        }
        if (past_end(&r) || !unmix(d->u, d->v, out, n, mix_bits, mix_res))
            return false;
        *frames = n;
    }
    return done && !past_end(&r);
}
