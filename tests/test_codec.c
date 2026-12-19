/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/* A program's own formats (codec.h): an encoder and a decoder of a test
 * format, "r16" (a header, then the PCM), added to a context, used by a
 * writer and by madrip_verify_files(); libmadrip's own replaced and
 * removed, in that context only. */

#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L /* mkdir */
#endif

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#define make_dir(p) _mkdir(p)
#else
#include <sys/stat.h>
#define make_dir(p) mkdir((p), 0777)
#endif

#include <madrip/madrip.h>

static int failures;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__,   \
                    #cond);                                                    \
            failures++;                                                        \
        }                                                                      \
    } while (0)

#define CHECK_OK(call, err)                                                    \
    do {                                                                       \
        madrip_status st_ = (call);                                            \
        if (st_ != MADRIP_OK) {                                                \
            fprintf(stderr, "%s:%d: %s: %s (%s)\n", __FILE__, __LINE__, #call, \
                    madrip_status_string(st_), (err).message);                 \
            failures++;                                                        \
        }                                                                      \
    } while (0)

/* ------------------------------------------------------------------ */
/* r16: "R16\0", the frames as 8 bytes little-endian, then the samples  */

enum { HEADER = 12 };

struct r16_settings {
    int marker; /* init's: 7; the "marker" option changes it */
};

struct r16_stream {
    madrip_file *file;
    uint64_t frames;
    int opened, closed;
};

static int closes; /* streams closed, across them all */

static void put_le64(unsigned char *p, uint64_t v)
{
    for (int i = 0; i < 8; i++)
        p[i] = (unsigned char)(v >> (8 * i));
}

static void r16_init(void *settings, void *data)
{
    ((struct r16_settings *)settings)->marker = *(const int *)data;
}

static madrip_status r16_set_option(void *settings, const char *name,
                                    const char *value, madrip_error *err)
{
    if (strcmp(name, "marker") != 0)
        return madrip_error_set(err, MADRIP_ERR_INVALID_ARGUMENT,
                                MADRIP_E_OPTION_UNKNOWN,
                                "r16 has no option \"%s\"", name);
    ((struct r16_settings *)settings)->marker = atoi(value);
    return MADRIP_OK;
}

static madrip_status r16_open(void *stream, const void *settings,
                              madrip_file *file, const madrip_tags *tags,
                              const madrip_picture *picture, uint64_t frames,
                              madrip_error *err)
{
    (void)settings;
    (void)tags;
    (void)picture;
    (void)frames;
    struct r16_stream *s = stream;
    s->file = file;
    s->opened = 1;
    unsigned char h[HEADER] = {'R', '1', '6', 0};
    return madrip_file_write(file, h, sizeof(h), err);
}

static madrip_status r16_write(void *stream, const int16_t *samples,
                               size_t frames, madrip_error *err)
{
    struct r16_stream *s = stream;
    unsigned char buf[4 * 256];
    while (frames) {
        size_t n = frames < 256 ? frames : 256;
        for (size_t i = 0; i < 2 * n; i++) {
            buf[2 * i] = (unsigned char)((uint16_t)samples[i] & 0xff);
            buf[2 * i + 1] = (unsigned char)((uint16_t)samples[i] >> 8);
        }
        madrip_status st = madrip_file_write(s->file, buf, 4 * n, err);
        if (st != MADRIP_OK)
            return st;
        s->frames += n;
        samples += 2 * n;
        frames -= n;
    }
    return MADRIP_OK;
}

/* The length, written into the header now that it is known. */
static madrip_status r16_finish(void *stream, madrip_error *err)
{
    struct r16_stream *s = stream;
    if (!madrip_file_can_seek(s->file))
        return MADRIP_OK;
    int64_t end = madrip_file_tell(s->file);
    unsigned char n[8];
    put_le64(n, s->frames);
    madrip_status st = madrip_file_seek(s->file, 4, err);
    if (st == MADRIP_OK)
        st = madrip_file_write(s->file, n, sizeof(n), err);
    /* Read back what was written, as an encoder that checks may. */
    unsigned char magic[4];
    size_t got = 0;
    if (st == MADRIP_OK)
        st = madrip_file_seek(s->file, 0, err);
    if (st == MADRIP_OK)
        st = madrip_file_read(s->file, magic, sizeof(magic), &got, err);
    if (st == MADRIP_OK && (got != 4 || memcmp(magic, "R16", 4) != 0))
        st = madrip_error_set(err, MADRIP_ERR_WRITE, MADRIP_CODE_NONE,
                              "r16: the header did not read back");
    if (st == MADRIP_OK)
        st = madrip_file_seek(s->file, end, err);
    return st;
}

static void r16_close(void *stream)
{
    ((struct r16_stream *)stream)->closed = 1;
    closes++;
}

static int seven = 7;

static const madrip_encoder_info r16_info = {
    .size = sizeof(madrip_encoder_info),
    .name = "r16",
    .description = "r16, a test's",
    .extension = "r16",
    .lossless = true,
    .options = "marker=7: a test's",
};

static madrip_encoder_class r16_encoder;

/* The decoder. */
static bool r16_recognise(void *data, const unsigned char *head, size_t len)
{
    (void)data;
    return len >= 4 && memcmp(head, "R16", 4) == 0;
}

static madrip_status r16_header(const char *path, FILE **f, uint64_t *frames,
                                madrip_error *err)
{
    unsigned char h[HEADER];
    if (!(*f = fopen(path, "rb")) || fread(h, 1, sizeof(h), *f) != sizeof(h)) {
        if (*f)
            fclose(*f);
        return madrip_error_set(err, MADRIP_ERR_READ, MADRIP_E_FILE_READ,
                                "%s: cannot read", path);
    }
    *frames = 0;
    for (int i = 0; i < 8; i++)
        *frames |= (uint64_t)h[4 + i] << (8 * i);
    return MADRIP_OK;
}

static madrip_status r16_probe(void *data, const char *path, uint64_t *frames,
                               madrip_error *err)
{
    (void)data;
    FILE *f;
    madrip_status st = r16_header(path, &f, frames, err);
    if (st == MADRIP_OK)
        fclose(f);
    return st;
}

/* @data, if not NULL, is how many frames short to read: a damaged file. */
static madrip_status r16_read(void *data, const char *path,
                              madrip_pcm_sink sink, void *sink_data,
                              madrip_error *err)
{
    FILE *f;
    uint64_t frames;
    madrip_status st = r16_header(path, &f, &frames, err);
    if (st != MADRIP_OK)
        return st;
    if (data)
        frames -= (uint64_t)*(const int *)data;
    unsigned char buf[4 * 256];
    int16_t samples[2 * 256];
    while (frames && st == MADRIP_OK) {
        size_t n = frames < 256 ? (size_t)frames : 256;
        if (fread(buf, 4, n, f) != n) {
            st = madrip_error_set(err, MADRIP_ERR_READ, MADRIP_E_FILE_DAMAGED,
                                  "%s: cut short", path);
            break;
        }
        for (size_t i = 0; i < 2 * n; i++)
            samples[i] = (int16_t)(uint16_t)(buf[2 * i] | buf[2 * i + 1] << 8);
        st = sink(sink_data, samples, n, err);
        frames -= n;
    }
    fclose(f);
    return st;
}

static madrip_status r16_read_tags(void *data, const char *path,
                                   madrip_tags *tags, madrip_error *err)
{
    (void)data;
    (void)path;
    return madrip_tags_set(tags, "TITLE", "from r16", err);
}

static const madrip_decoder_info r16_decoder_info = {
    .size = sizeof(madrip_decoder_info),
    .name = "r16",
    .description = "r16, a test's",
    .lossless = true,
};
static const madrip_decoder_info r16_lossy_info = {
    .size = sizeof(madrip_decoder_info),
    .name = "r16",
    .description = "r16, lossy",
    .lossless = false,
};

static madrip_decoder_class r16_decoder;

/* ------------------------------------------------------------------ */

enum { FRAMES = 44100 }; /* a second: 75 sectors */

static int16_t audio[2 * FRAMES];

/* One track, @frames of audio, by @ctx's @format to @path. */
static bool write_track(madrip_ctx *ctx, const char *format, const char *path,
                        madrip_error *err)
{
    madrip_output *out = madrip_output_new(ctx, format, err);
    if (!out)
        return false;
    madrip_writer *w = madrip_writer_open(1, &out, &path, NULL, FRAMES, err);
    bool ok = w && madrip_writer_sink(w, audio, FRAMES, err) == MADRIP_OK;
    if (w && ok)
        ok = madrip_writer_finish(w, err) == MADRIP_OK;
    else if (w)
        madrip_writer_abort(w);
    madrip_output_free(out);
    return ok;
}

static void write_cue(const char *path, const char *file)
{
    FILE *f = fopen(path, "w");
    if (!f)
        return;
    fprintf(f, "FILE \"%s\" WAVE\n  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n",
            file);
    fclose(f);
}

/* @cue verified by @ctx's decoders, without databases: its one track's
 * CRC32 in @crc, or the error. */
static madrip_status verify(madrip_ctx *ctx, const char *cue, uint32_t *crc,
                            madrip_error *err)
{
    madrip_verify_options o;
    madrip_verify_options_init(&o);
    o.cue = cue;
    o.find_log = false;
    o.verify_count = 0;
    madrip_verify_report *r = madrip_verify_files(ctx, &o, err);
    if (!r)
        return err->status;
    const madrip_verify_track *t = madrip_verify_track_at(r, 0);
    madrip_status st = r->count == 1 && t ? MADRIP_OK : MADRIP_ERR_PARSE;
    if (t)
        *crc = t->sums.crc32;
    madrip_verify_report_free(r);
    return st;
}

static char *join(const char *dir, const char *name)
{
    size_t n = strlen(dir) + strlen(name) + 2;
    char *p = malloc(n);
    if (p)
        snprintf(p, n, "%s/%s", dir, name);
    return p;
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: test_codec WORKDIR\n");
        return 2;
    }
    const char *dir = argv[1];
    make_dir(dir);
    for (int i = 0; i < 2 * FRAMES; i++)
        audio[i] = (int16_t)((i * 7919) % 65536 - 32768);

    madrip_encoder_class_init(&r16_encoder);
    r16_encoder.info = &r16_info;
    r16_encoder.data = &seven;
    r16_encoder.settings_size = sizeof(struct r16_settings);
    r16_encoder.init = r16_init;
    r16_encoder.set_option = r16_set_option;
    r16_encoder.stream_size = sizeof(struct r16_stream);
    r16_encoder.open = r16_open;
    r16_encoder.write = r16_write;
    r16_encoder.finish = r16_finish;
    r16_encoder.close = r16_close;
    madrip_decoder_class_init(&r16_decoder);
    r16_decoder.info = &r16_decoder_info;
    r16_decoder.recognise = r16_recognise;
    r16_decoder.probe = r16_probe;
    r16_decoder.read = r16_read;
    r16_decoder.read_tags = r16_read_tags;

    madrip_error err;
    madrip_ctx *ctx = madrip_ctx_new(&err);
    CHECK(ctx != NULL);
    if (!ctx)
        return 1;
    madrip_ctx_set_offline(ctx, true);

    /* libmadrip's own, alike for a NULL context and a new one. */
    size_t builtin = 0;
    while (madrip_encoder_get(NULL, builtin))
        builtin++;
    CHECK(builtin == 8);
    CHECK(madrip_encoder_get(ctx, builtin) == NULL);
    CHECK(madrip_encoder_find(ctx, "flac") != NULL);
    size_t decoders = 0;
    for (const madrip_decoder_info *d; (d = madrip_decoder_get(NULL, decoders));
         decoders++)
        CHECK(d->size == sizeof(*d) && d->lossless);
    CHECK(decoders == 5);
    CHECK(madrip_decoder_find(NULL, "wav") &&
          madrip_decoder_find(NULL, "wav")->available);

    /* A class without what it needs, or with a bad name. */
    madrip_encoder_class bad;
    madrip_encoder_class_init(&bad);
    bad.info = &r16_info;
    CHECK(madrip_ctx_add_encoder(ctx, &bad, &err) ==
              MADRIP_ERR_INVALID_ARGUMENT &&
          err.code == MADRIP_E_INVALID_ARGUMENTS);
    madrip_encoder_info bad_name = r16_info;
    bad_name.name = "R 16";
    madrip_encoder_class named = r16_encoder;
    named.info = &bad_name;
    CHECK(madrip_ctx_add_encoder(ctx, &named, &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);

    /* Added: after libmadrip's, its info as given, available. */
    CHECK_OK(madrip_ctx_add_encoder(ctx, &r16_encoder, &err), err);
    CHECK_OK(madrip_ctx_add_decoder(ctx, &r16_decoder, &err), err);
    const madrip_encoder_info *info = madrip_encoder_get(ctx, builtin);
    CHECK(info && strcmp(info->name, "r16") == 0 && info->available &&
          info->lossless && info->size == sizeof(*info));
    CHECK(madrip_encoder_find(NULL, "r16") == NULL);
    CHECK(madrip_decoder_get(ctx, decoders) &&
          strcmp(madrip_decoder_get(ctx, decoders)->name, "r16") == 0);

    /* Its settings: init's, with its data; its option. */
    madrip_output *out = madrip_output_new(ctx, "r16", &err);
    CHECK(out && strcmp(madrip_output_encoder(out)->name, "r16") == 0);
    if (out) {
        CHECK_OK(madrip_output_set_option(out, "marker", "3", &err), err);
        CHECK(madrip_output_set_option(out, "colour", "3", &err) ==
                  MADRIP_ERR_INVALID_ARGUMENT &&
              err.code == MADRIP_E_OPTION_UNKNOWN &&
              strstr(err.message, "colour"));
        madrip_output_free(out);
    }
    CHECK(madrip_output_new(NULL, "r16", &err) == NULL &&
          err.code == MADRIP_E_UNKNOWN_FORMAT);

    /* Written by it, read back by its decoder: the audio a WAV file has. */
    char *r16 = join(dir, "a.r16"), *wav = join(dir, "a.wav");
    char *cue_r16 = join(dir, "r16.cue"), *cue_wav = join(dir, "wav.cue");
    if (!r16 || !wav || !cue_r16 || !cue_wav)
        return 1;
    remove(r16);
    remove(wav);
    closes = 0;
    CHECK(write_track(ctx, "r16", r16, &err));
    CHECK(closes == 1);
    CHECK(write_track(ctx, "wav", wav, &err));
    write_cue(cue_r16, "a.r16");
    write_cue(cue_wav, "a.wav");
    uint32_t crc_r16 = 0, crc_wav = 1;
    CHECK_OK(verify(ctx, cue_r16, &crc_r16, &err), err);
    CHECK_OK(verify(ctx, cue_wav, &crc_wav, &err), err);
    CHECK(crc_r16 == crc_wav);

    /* A decoder that gives less than it said: damaged. */
    int short_by = 10;
    madrip_decoder_class cut = r16_decoder;
    cut.data = &short_by;
    CHECK_OK(madrip_ctx_add_decoder(ctx, &cut, &err), err);
    CHECK(verify(ctx, cue_r16, &crc_r16, &err) == MADRIP_ERR_PARSE &&
          err.code == MADRIP_E_FILE_DAMAGED);

    /* A lossy decoder of it: recognised, and refused. */
    madrip_decoder_class lossy = r16_decoder;
    lossy.info = &r16_lossy_info;
    lossy.probe = NULL;
    lossy.read = NULL;
    CHECK_OK(madrip_ctx_add_decoder(ctx, &lossy, &err), err);
    CHECK(madrip_decoder_find(ctx, "r16") &&
          !madrip_decoder_find(ctx, "r16")->lossless);
    CHECK(verify(ctx, cue_r16, &crc_r16, &err) == MADRIP_ERR_UNSUPPORTED &&
          err.code == MADRIP_E_FILE_NOT_LOSSLESS);
    /* Removed: a format madrip does not know. */
    CHECK_OK(madrip_ctx_remove_decoder(ctx, "r16", &err), err);
    CHECK(madrip_decoder_find(ctx, "r16") == NULL);
    CHECK(verify(ctx, cue_r16, &crc_r16, &err) == MADRIP_ERR_UNSUPPORTED &&
          err.code == MADRIP_E_FILE_NOT_LOSSLESS);
    CHECK(madrip_ctx_remove_decoder(ctx, "r16", &err) == MADRIP_ERR_NOT_FOUND);

    /* libmadrip's own replaced: "wav" writes r16, and its decoder reads
     * the WAV files too, in this context alone. */
    madrip_encoder_info as_wav = r16_info;
    as_wav.name = "wav";
    madrip_encoder_class wav_class = r16_encoder;
    wav_class.info = &as_wav;
    CHECK_OK(madrip_ctx_add_encoder(ctx, &wav_class, &err), err);
    CHECK(madrip_encoder_get(ctx, builtin) &&
          strcmp(madrip_encoder_get(ctx, builtin)->name, "r16") == 0);
    CHECK(madrip_encoder_get(ctx, builtin + 1) == NULL);
    CHECK(strcmp(madrip_encoder_find(ctx, "wav")->description,
                 "r16, a test's") == 0);
    CHECK(strcmp(madrip_encoder_find(NULL, "wav")->description,
                 "r16, a test's") != 0);
    remove(wav);
    CHECK(write_track(ctx, "wav", wav, &err));
    FILE *f = fopen(wav, "rb");
    char magic[4] = {0};
    CHECK(f && fread(magic, 1, 4, f) == 4 && memcmp(magic, "R16", 4) == 0);
    if (f)
        fclose(f);

    /* libmadrip's own removed: mp3 is not a format here, still elsewhere. */
    CHECK_OK(madrip_ctx_remove_encoder(ctx, "mp3", &err), err);
    CHECK(madrip_encoder_find(ctx, "mp3") == NULL);
    CHECK(madrip_encoder_find(NULL, "mp3") != NULL);
    CHECK(madrip_output_new(ctx, "mp3", &err) == NULL &&
          err.status == MADRIP_ERR_INVALID_ARGUMENT &&
          err.code == MADRIP_E_UNKNOWN_FORMAT);
    CHECK(madrip_ctx_remove_encoder(ctx, "mp3", &err) == MADRIP_ERR_NOT_FOUND);
    /* And libmadrip's WAV decoder: a WAV file is then not read. */
    CHECK_OK(madrip_ctx_remove_decoder(ctx, "wav", &err), err);
    remove(wav);
    madrip_ctx *plain = madrip_ctx_new(&err);
    CHECK(plain && write_track(plain, "wav", wav, &err));
    CHECK(verify(ctx, cue_wav, &crc_wav, &err) == MADRIP_ERR_UNSUPPORTED &&
          err.code == MADRIP_E_FILE_NOT_LOSSLESS);
    if (plain) {
        madrip_ctx_set_offline(plain, true);
        CHECK_OK(verify(plain, cue_wav, &crc_wav, &err), err);
        madrip_ctx_free(plain);
    }

    madrip_ctx_free(ctx);
    free(r16);
    free(wav);
    free(cue_r16);
    free(cue_wav);
    if (failures)
        fprintf(stderr, "%d checks failed\n", failures);
    return failures ? 1 : 0;
}
