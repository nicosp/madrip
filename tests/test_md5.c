/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * MD5 against RFC 1321's test suite, fed whole and a byte at a time,
 * and samples hashed as their little-endian bytes.
 */

#include "md5.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

static void hex(const unsigned char d[16], char out[33])
{
    for (int i = 0; i < 16; i++)
        snprintf(out + 2 * i, 3, "%02x", d[i]);
}

static void check(const char *what, const unsigned char d[16], const char *want)
{
    char got[33];
    hex(d, got);
    if (strcmp(got, want) != 0) {
        fprintf(stderr, "%s: %s, not %s\n", what, got, want);
        failures++;
    }
}

int main(void)
{
    static const char *const suite[][2] = {
        {"", "d41d8cd98f00b204e9800998ecf8427e"},
        {"a", "0cc175b9c0f1b6a831c399e269772661"},
        {"abc", "900150983cd24fb0d6963f7d28e17f72"},
        {"message digest", "f96b697d7cb7938d525a2f31aaf161d0"},
        {"abcdefghijklmnopqrstuvwxyz", "c3fcd3d76192e4007dfb496cca67e13b"},
        {"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789",
         "d174ab98d277d9f5a5611c2c9f419d9f"},
        {"1234567890123456789012345678901234567890123456789012345678901234"
         "5678901234567890",
         "57edf4a22be3c955ac49da2e2107b67a"},
    };
    unsigned char d[16];
    madrip_md5 m;
    for (size_t i = 0; i < sizeof(suite) / sizeof(suite[0]); i++) {
        madrip_md5_init(&m);
        madrip_md5_update(&m, suite[i][0], strlen(suite[i][0]));
        madrip_md5_final(&m, d);
        check(suite[i][0], d, suite[i][1]);
        madrip_md5_init(&m);
        for (const char *p = suite[i][0]; *p; p++)
            madrip_md5_update(&m, p, 1);
        madrip_md5_final(&m, d);
        check(suite[i][0], d, suite[i][1]);
    }

    /* A million a's, in pieces that cross the 64-byte blocks. */
    char *a = malloc(1000000);
    if (!a)
        return 1;
    memset(a, 'a', 1000000);
    madrip_md5_init(&m);
    for (size_t at = 0, n = 1; at < 1000000; at += n, n = n % 97 + 13)
        madrip_md5_update(&m, a + at, at + n > 1000000 ? 1000000 - at : n);
    madrip_md5_final(&m, d);
    check("a million a's", d, "7707d6ae4e027c70eea2a935c2296f21");
    free(a);

    /* Samples: "abc" and a byte more, as 0x6261 and 0x6463, little-endian
     * whatever the machine's order; and a negative one. */
    const int16_t s[2] = {0x6261, 0x6463};
    madrip_md5_init(&m);
    madrip_md5_samples(&m, s, 2);
    madrip_md5_final(&m, d);
    check("samples", d, "e2fc714c4727ee9395f324cd2e7f331f"); /* "abcd" */
    const int16_t neg[1] = {-2}; /* fe ff */
    unsigned char want[2] = {0xfe, 0xff}, d2[16];
    madrip_md5_init(&m);
    madrip_md5_samples(&m, neg, 1);
    madrip_md5_final(&m, d);
    madrip_md5_init(&m);
    madrip_md5_update(&m, want, 2);
    madrip_md5_final(&m, d2);
    if (memcmp(d, d2, 16) != 0) {
        fprintf(stderr, "a negative sample is not hashed as fe ff\n");
        failures++;
    }
    return failures != 0;
}
