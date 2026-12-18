/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * madrip's ALAC (lib/src/alac.c, enc_alac.c) alone, for test_alac.py:
 *   alac_tool encode IN.pcm OUT.m4a [FRAMES]
 * encodes raw CD audio (16-bit stereo, this machine's byte order), given
 * to the encoder FRAMES at a time (1000 if not given);
 *   alac_tool decode IN.m4a OUT.pcm
 * decodes it back.  Exits 3 on what is not ALAC of CD audio, or damaged.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "alac.h"
#include "compat.h"
#include "encoder.h"

static madrip_status sink(void *opaque, const int16_t *samples, size_t frames,
                          madrip_error *err)
{
    (void)err;
    return fwrite(samples, 4, frames, opaque) != frames ? MADRIP_ERR_WRITE
                                                        : MADRIP_OK;
}

static int fail(const madrip_error *err, madrip_status st)
{
    fprintf(stderr, "%s\n", err->message);
    return st == MADRIP_ERR_PARSE || st == MADRIP_ERR_UNSUPPORTED ? 3 : 1;
}

static int encode(const char *in_path, const char *out_path, size_t chunk)
{
    FILE *in = madrip_fopen(in_path, "rb");
    FILE *out = madrip_fopen(out_path, "w+b");
    if (!in || !out) {
        fprintf(stderr, "cannot open the files\n");
        return 1;
    }
    const madrip_encoder *e = &madrip_encoder_alac;
    void *stream = calloc(1, e->stream_size);
    int16_t *buf = malloc(chunk * 4);
    madrip_error err;
    madrip_tags *tags = madrip_tags_new(NULL);
    madrip_tags_add(tags, "TITLE", "alac_tool", NULL);
    madrip_status st = e->open(stream, NULL, out, tags, NULL, 0, &err);
    size_t n;
    while (st == MADRIP_OK && (n = fread(buf, 4, chunk, in)) > 0)
        st = e->write(stream, buf, n, &err);
    if (st == MADRIP_OK)
        st = e->finish(stream, &err);
    e->close(stream);
    madrip_tags_free(tags);
    free(stream);
    free(buf);
    fclose(in);
    if (fclose(out) != 0 && st == MADRIP_OK)
        return 1;
    return st == MADRIP_OK ? 0 : fail(&err, st);
}

static int decode(const char *in_path, const char *out_path)
{
    FILE *out = madrip_fopen(out_path, "wb");
    if (!out) {
        fprintf(stderr, "cannot open %s\n", out_path);
        return 1;
    }
    madrip_error err;
    uint64_t frames = 0;
    madrip_status st = madrip_alac_probe(in_path, &frames, &err);
    if (st == MADRIP_OK)
        st = madrip_alac_read(in_path, sink, out, &err);
    if (fclose(out) != 0 && st == MADRIP_OK)
        return 1;
    if (st != MADRIP_OK)
        return fail(&err, st);
    printf("%llu\n", (unsigned long long)frames);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc >= 4 && strcmp(argv[1], "encode") == 0)
        return encode(argv[2], argv[3],
                      argc > 4 ? (size_t)strtoul(argv[4], NULL, 10) : 1000);
    if (argc == 4 && strcmp(argv[1], "decode") == 0)
        return decode(argv[2], argv[3]);
    fprintf(stderr, "usage: alac_tool encode IN.pcm OUT.m4a [FRAMES]\n"
                    "       alac_tool decode IN.m4a OUT.pcm\n");
    return 2;
}
