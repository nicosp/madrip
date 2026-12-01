/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Repairing from the CTDB's data (ctdbfix.c) against CUETools' own test
 * vectors (CUETools.TestParity/CDRepairDecodeTest.cs): its test disc,
 * one track of 9801 sectors of .NET's Random(2423) bytes, has these
 * syndromes and CRC, and a rip of it with 2940 samples damaged, at the
 * same offset or 48 samples off, is repaired.
 *
 *   test_ctdbfix entry PCM PARITY
 *
 * makes a CTDB entry of the disc audio in the raw file PCM (from the
 * first audio track's start to the audio's end, 16-bit little-endian
 * stereo) for test_metadata.py's fake CTDB: it prints its CRC and column
 * 0's 8 syndromes in base64, and writes its parity file to PARITY.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ctdbfix.h"

static int failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__,           \
                    __LINE__, #cond);                                        \
            failures++;                                                      \
        }                                                                    \
    } while (0)

/* .NET's System.Random(seed), the legacy subtractive generator. */
struct net_random {
    int32_t sa[56];
    int inext, inextp;
};

#define MBIG 2147483647

static void net_random_init(struct net_random *r, int32_t seed)
{
    int32_t mj = 161803398 - (seed < 0 ? -seed : seed);
    int32_t mk = 1;
    memset(r, 0, sizeof(*r));
    r->sa[55] = mj;
    for (int i = 1; i < 55; i++) {
        int ii = 21 * i % 55;
        r->sa[ii] = mk;
        mk = mj - mk;
        if (mk < 0)
            mk += MBIG;
        mj = r->sa[ii];
    }
    for (int k = 1; k < 5; k++)
        for (int i = 1; i < 56; i++) {
            r->sa[i] -= r->sa[1 + (i + 30) % 55];
            if (r->sa[i] < 0)
                r->sa[i] += MBIG;
        }
    r->inext = 0;
    r->inextp = 21;
}

static int32_t net_random_sample(struct net_random *r)
{
    if (++r->inext >= 56)
        r->inext = 1;
    if (++r->inextp >= 56)
        r->inextp = 1;
    int32_t v = r->sa[r->inext] - r->sa[r->inextp];
    if (v == MBIG)
        v--;
    if (v < 0)
        v += MBIG;
    r->sa[r->inext] = v;
    return v;
}

static int32_t net_random_next(struct net_random *r, int32_t lo, int32_t hi)
{
    return (int32_t)((double)net_random_sample(r) * (1.0 / MBIG) *
                     (double)(hi - lo)) +
           lo;
}

static int cmp_i32(const void *a, const void *b)
{
    int32_t x = *(const int32_t *)a, y = *(const int32_t *)b;
    return x < y ? -1 : x > y;
}

/* CUETools' NoiseAndErrorsGenerator: @samples stereo samples of
 * Random(@seed)'s bytes, from @offset samples in, @errors of them
 * damaged. */
static unsigned char *noise(int32_t seed, int32_t offset, size_t samples,
                            int errors)
{
    struct net_random r;
    net_random_init(&r, seed);
    for (int64_t i = 0; i < (int64_t)offset * 4; i++)
        net_random_sample(&r);
    unsigned char *b = malloc(samples * 4);
    if (!b)
        return NULL;
    for (size_t i = 0; i < samples * 4; i++)
        b[i] = (unsigned char)(net_random_sample(&r) % 256);
    if (errors) {
        int32_t *at = malloc((size_t)errors * sizeof(*at));
        if (!at) {
            free(b);
            return NULL;
        }
        net_random_init(&r, seed);
        for (int i = 0; i < errors; i++)
            at[i] = net_random_next(&r, 0, (int32_t)samples);
        qsort(at, (size_t)errors, sizeof(*at), cmp_i32);
        net_random_init(&r, seed);
        for (int i = 0; i < errors; i++)
            for (int k = 0; k < 4; k++)
                b[(size_t)at[i] * 4 + (size_t)k] ^=
                    (unsigned char)net_random_next(&r, 1, 255);
        free(at);
    }
    return b;
}

static ctdbfix *read_disc(const unsigned char *b, size_t samples)
{
    ctdbfix *f = ctdbfix_new((uint64_t)samples * 2);
    if (!f)
        return NULL;
    enum { CHUNK = 4096 };
    int16_t buf[CHUNK * 2];
    for (size_t at = 0; at < samples; at += CHUNK) {
        size_t n = samples - at < CHUNK ? samples - at : CHUNK;
        for (size_t i = 0; i < n * 2; i++) {
            unsigned v = (unsigned)b[(at + i / 2) * 4 + (i % 2) * 2] |
                         (unsigned)b[(at + i / 2) * 4 + (i % 2) * 2 + 1]
                             << 8;
            buf[i] = (int16_t)(v >= 0x8000 ? (int)v - 0x10000 : (int)v);
        }
        ctdbfix_feed(f, buf, n);
    }
    return f;
}

static size_t base64_decode(const char *s, unsigned char *out)
{
    static const char abc[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t n = 0;
    unsigned acc = 0;
    int bits = 0;
    for (; *s && *s != '='; s++) {
        const char *p = strchr(abc, *s);
        acc = acc << 6 | (unsigned)(p - abc);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out[n++] = (unsigned char)(acc >> bits);
        }
    }
    return n;
}

/* CUETools' Syndrome2Bytes(GetSyndrome(16, 4, offset)): base64 of
 * S_y[i], i < 16, y < 4, little-endian, i-major. */
static void check_syndromes(const ctdbfix *f, int32_t offset,
                            const char *want64)
{
    unsigned char want[128];
    CHECK(base64_decode(want64, want) == 128);
    int ok = 1;
    for (int y = 0; y < 4; y++) {
        uint16_t s[16];
        ctdbfix_syndromes(f, offset, y, 16, s);
        for (int i = 0; i < 16; i++) {
            unsigned w = (unsigned)want[(i * 4 + y) * 2] |
                         (unsigned)want[(i * 4 + y) * 2 + 1] << 8;
            ok &= s[i] == w;
        }
    }
    if (!ok)
        fprintf(stderr, "syndromes at offset %d differ\n", (int)offset);
    CHECK(ok);
}

#define SECTORS 9801
#define SAMPLES ((size_t)SECTORS * 588)
#define SEED 2423
#define START (32 * 588)
#define ERRORS (CTDBFIX_STRIDE / 4)

/* The entry's syndrome file, from the reference disc. */
static uint16_t *entry_file(const ctdbfix *ref, int npar)
{
    uint16_t *file = malloc((size_t)npar * CTDBFIX_STRIDE * sizeof(*file));
    if (!file)
        return NULL;
    for (int y = 0; y < CTDBFIX_STRIDE; y++) {
        uint16_t s[CTDBFIX_NPAR];
        ctdbfix_syndromes(ref, 0, y, npar, s);
        for (int x = 0; x < npar; x++)
            file[(size_t)x * CTDBFIX_STRIDE + (size_t)y] = s[x];
    }
    return file;
}

/* Column 0's syndromes, from the file, as an entry's syndrome="...". */
static void column0(const uint16_t *file, int npar, uint16_t *s0)
{
    for (int x = 0; x < npar; x++)
        s0[x] = file[(size_t)x * CTDBFIX_STRIDE];
}

/* A rip of the reference, @shift samples off, with errors: repaired? */
static void check_repair(const ctdbfix *ref, const unsigned char *good,
                         uint32_t ref_crc, int32_t shift, int npar,
                         int want_ok)
{
    unsigned char *bad = noise(SEED, START + shift, SAMPLES, ERRORS);
    ctdbfix *f = bad ? read_disc(bad, SAMPLES) : NULL;
    uint16_t *file = entry_file(ref, npar);
    CHECK(f && file);
    if (!f || !file)
        goto done;
    int32_t offset = 99999;
    bool exact = true;
    uint16_t s0[CTDBFIX_NPAR];
    column0(file, npar, s0);
    CHECK(ctdbfix_find_offset(f, s0, npar, ref_crc, &offset, &exact));
    CHECK(offset == shift && !exact);
    ctdbfix_fix *fixes = NULL;
    size_t count = 0;
    int ok = ctdbfix_decode(f, file, npar, ref_crc, offset, &fixes, &count);
    if (ok != want_ok)
        fprintf(stderr, "shift %d npar %d: decode %s\n", (int)shift, npar,
                ok ? "worked" : "failed");
    CHECK(ok == want_ok);
    if (ok) {
        /* Fixed, the rip's window is the reference's, moved. */
        for (size_t i = 0; i < count; i++) {
            bad[fixes[i].word * 2] ^= (unsigned char)fixes[i].mask;
            bad[fixes[i].word * 2 + 1] ^= (unsigned char)(fixes[i].mask >> 8);
        }
        size_t from = (size_t)CTDBFIX_STRIDE * 2;
        size_t to = (size_t)(ctdbfix_words(f) - CTDBFIX_STRIDE -
                             ctdbfix_words(f) % CTDBFIX_STRIDE) *
                    2;
        /* rip[w] = ref[w + 2 shift] */
        CHECK(memcmp(bad + from - (size_t)(4 * shift),
                     good + from, to - from) == 0);
        ctdbfix *fixed = read_disc(bad, SAMPLES);
        uint32_t crc = 0;
        CHECK(fixed && ctdbfix_crc(fixed, -offset, &crc) && crc == ref_crc);
        ctdbfix_free(fixed);
        fprintf(stderr, "shift %d npar %d: %zu words fixed\n", (int)shift,
                npar, count);
        CHECK(count > 5000 && count <= ERRORS * 2);
    }
    free(fixes);
done:
    free(file);
    ctdbfix_free(f);
    free(bad);
}

static void base64_print(const unsigned char *b, size_t n)
{
    static const char abc[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (size_t i = 0; i < n; i += 3) {
        unsigned v = (unsigned)b[i] << 16 |
                     (i + 1 < n ? (unsigned)b[i + 1] << 8 : 0) |
                     (i + 2 < n ? b[i + 2] : 0);
        putchar(abc[v >> 18 & 63]);
        putchar(abc[v >> 12 & 63]);
        putchar(i + 1 < n ? abc[v >> 6 & 63] : '=');
        putchar(i + 2 < n ? abc[v & 63] : '=');
    }
}

static int make_entry(const char *pcm, const char *parity)
{
    FILE *f = fopen(pcm, "rb");
    if (!f)
        return 1;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    rewind(f);
    unsigned char *b = size > 0 ? malloc((size_t)size) : NULL;
    if (!b || fread(b, 1, (size_t)size, f) != (size_t)size) {
        fclose(f);
        free(b);
        return 1;
    }
    fclose(f);
    ctdbfix *fix = read_disc(b, (size_t)size / 4);
    free(b);
    uint16_t *file = fix ? entry_file(fix, 8) : NULL;
    uint32_t crc;
    if (!file || !ctdbfix_crc(fix, 0, &crc)) {
        ctdbfix_free(fix);
        free(file);
        return 1;
    }
    unsigned char s0[16];
    for (int x = 0; x < 8; x++) {
        s0[2 * x] = (unsigned char)file[(size_t)x * CTDBFIX_STRIDE];
        s0[2 * x + 1] = (unsigned char)(file[(size_t)x * CTDBFIX_STRIDE] >> 8);
    }
    FILE *out = fopen(parity, "wb");
    int ret = out ? 0 : 1;
    for (size_t i = 0; out && i < (size_t)8 * CTDBFIX_STRIDE; i++) {
        unsigned char w[2] = {(unsigned char)file[i],
                              (unsigned char)(file[i] >> 8)};
        if (fwrite(w, 1, 2, out) != 2)
            ret = 1;
    }
    if (out && fclose(out) != 0)
        ret = 1;
    printf("%08x ", (unsigned)crc);
    base64_print(s0, sizeof(s0));
    putchar('\n');
    ctdbfix_free(fix);
    free(file);
    return ret;
}

int main(int argc, char **argv)
{
    if (argc == 4 && strcmp(argv[1], "entry") == 0)
        return make_entry(argv[2], argv[3]);
    unsigned char *good = noise(SEED, START, SAMPLES, 0);
    ctdbfix *ref = good ? read_disc(good, SAMPLES) : NULL;
    CHECK(ref != NULL);
    if (!ref)
        return 1;
    CHECK(ctdbfix_words(ref) == 11525976);
    CHECK(ctdbfix_stridecount(ref) == 978);
    uint32_t crc = 0;
    CHECK(ctdbfix_crc(ref, 0, &crc) && crc == 377539636u);

    check_syndromes(ref, 0,
        "DP5e7sS+kHjtAEb/o599As2tA3puoW+wuWA5hT1cZxCBRs0bU7Ow3jyLb97/pW1Y"
        "jt6H3pph7zKa+hFsT6Wct1r7IciaQ8QUhvzxCof3sJEnJZERL/LnLGrfbjkmdw6w"
        "Z0PJjSD5cmwGKFvLpslT/OYwc5M3fbmmFmVDJWRvQdE=");
    check_syndromes(ref, 48,
        "x5gK5qlKM0HjrEEWOVHQX5VRqD0FtDWGqO/JP2ArcdR0yxE04pdR6B06J3iXbKv9"
        "CghrqvNiq+AlMAVWr/pm7bp5s3s+v5Bo3oYpQymmtd0FDKaZ4GQhi9yDu0Vm22j0"
        "Cllf5fLPFixhRMCBN/3S3t8IeHtVfmo5Vw0icN7OTHo=");
    check_syndromes(ref, -48,
        "wDLTEG5XPVhGlH8fuucGl8St2G/jGLyN3dByVGzOWeZ0CzI1M9jJq4DLj8A3XsMh"
        "8u80yvCq36SHXU+iO5cpVcfyiu08pqO1PjPUynqQa/aOcjbFhwjaEZePD42rQCBV"
        "dhViBeBEYzMhCTKroorw/Tt0AFC+NlRCMOsUmzSlsRU=");

    /* The disc itself: at offset 0, nothing to repair. */
    uint16_t *file = entry_file(ref, 8);
    int32_t offset = 99;
    bool exact = false;
    uint16_t s0[CTDBFIX_NPAR];
    if (file)
        column0(file, 8, s0);
    CHECK(file && ctdbfix_find_offset(ref, s0, 8, crc, &offset, &exact));
    CHECK(offset == 0 && exact);
    free(file);

    check_repair(ref, good, crc, 0, 16, 1);
    check_repair(ref, good, crc, 0, 8, 1);
    check_repair(ref, good, crc, 0, 4, 0);
    check_repair(ref, good, crc, 48, 16, 1);
    check_repair(ref, good, crc, -48, 8, 1);

    /* Too short to have a window. */
    CHECK(ctdbfix_new(39 * 588 * 2) == NULL);

    ctdbfix_free(ref);
    free(good);
    if (failures)
        fprintf(stderr, "%d checks failed\n", failures);
    return failures ? 1 : 0;
}
