/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/* A context's formats: libmadrip's own, which every context starts with,
 * and what a program adds, replaces or removes (codec.h).  A context
 * keeps no list of its own until the program changes one. */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "codecs.h"
#include "internal.h"
#include <madrip/codec.h>
#include <madrip/core.h>

/* The formats this build left out: known, so that asking for one says
 * why it cannot be had. */
#ifndef MADRIP_HAVE_FLAC
static const madrip_encoder flac_missing = {.info = {MADRIP_INFO_FLAC}};
#define madrip_encoder_flac flac_missing
#endif
#ifndef MADRIP_HAVE_MP3
static const madrip_encoder mp3_missing = {.info = {MADRIP_INFO_MP3}};
#define madrip_encoder_mp3 mp3_missing
#endif
#ifndef MADRIP_HAVE_OPUS
static const madrip_encoder opus_missing = {.info = {MADRIP_INFO_OPUS}};
#define madrip_encoder_opus opus_missing
#endif
#ifndef MADRIP_HAVE_WAVPACK
static const madrip_encoder wavpack_missing = {.info = {MADRIP_INFO_WAVPACK}};
#define madrip_encoder_wavpack wavpack_missing
#endif

static const madrip_encoder *const builtin_encoders[] = {
    &madrip_encoder_flac, &madrip_encoder_opus,    &madrip_encoder_mp3,
    &madrip_encoder_alac, &madrip_encoder_wavpack, &madrip_encoder_wav,
    &madrip_encoder_aiff, &madrip_encoder_pcm,
};
#define BUILTIN_ENCODERS (sizeof(builtin_encoders) / sizeof(*builtin_encoders))

static bool at(const unsigned char *head, size_t len, size_t from,
               const char *magic)
{
    size_t n = strlen(magic);
    return len >= from + n && memcmp(head + from, magic, n) == 0;
}

static bool is_wav(const unsigned char *head, size_t len)
{
    return at(head, len, 0, "RIFF");
}
static bool is_aiff(const unsigned char *head, size_t len)
{
    return at(head, len, 0, "FORM");
}
static bool is_flac(const unsigned char *head, size_t len)
{
    return at(head, len, 0, "fLaC");
}
static bool is_mp4(const unsigned char *head, size_t len)
{
    return at(head, len, 4, "ftyp");
}
static bool is_wavpack(const unsigned char *head, size_t len)
{
    return at(head, len, 0, "wvpk");
}

#ifdef MADRIP_HAVE_FLAC
#define FLAC_AVAILABLE true
#else
#define FLAC_AVAILABLE false
#endif
#ifdef MADRIP_HAVE_WAVPACK
#define WAVPACK_AVAILABLE true
#else
#define WAVPACK_AVAILABLE false
#endif

#define DECODER_INFO(n, d, a, l)                                               \
    {.size = sizeof(madrip_decoder_info),                                      \
     .name = (n),                                                              \
     .description = (d),                                                       \
     .lossless = true,                                                         \
     .available = (a),                                                         \
     .library = (l)}

static const struct decoder_entry builtin_decoders[] = {
    {DECODER_INFO("wav", "WAV: PCM with a RIFF header", true, NULL),
     DECODER_WAV, is_wav, NULL},
    {DECODER_INFO("aiff", "AIFF: PCM, big-endian", true, NULL), DECODER_AIFF,
     is_aiff, NULL},
    {DECODER_INFO("flac", "FLAC (Free Lossless Audio Codec)", FLAC_AVAILABLE,
                  "libFLAC"),
     DECODER_FLAC, is_flac, NULL},
    {DECODER_INFO("alac", "ALAC (Apple Lossless), in .m4a", true, NULL),
     DECODER_ALAC, is_mp4, NULL},
    {DECODER_INFO("wavpack", "WavPack, lossless", WAVPACK_AVAILABLE, "WavPack"),
     DECODER_WAVPACK, is_wavpack, NULL},
};
#define BUILTIN_DECODERS (sizeof(builtin_decoders) / sizeof(*builtin_decoders))

/* The encoders as entries, made once. */
static struct encoder_entry default_encoders[BUILTIN_ENCODERS];
static madrip_once defaults_once = MADRIP_ONCE_INIT;

static void make_defaults(void)
{
    for (size_t i = 0; i < BUILTIN_ENCODERS; i++) {
        default_encoders[i].info = builtin_encoders[i]->info;
        default_encoders[i].builtin = builtin_encoders[i];
    }
}

struct madrip_codecs {
    struct encoder_entry *encoders;
    size_t encoder_count;
    struct decoder_entry *decoders;
    size_t decoder_count;
};

const struct encoder_entry *codecs_encoders(const madrip_ctx *ctx,
                                            size_t *count)
{
    if (ctx && ctx->codecs) {
        *count = ctx->codecs->encoder_count;
        return ctx->codecs->encoders;
    }
    madrip_call_once(&defaults_once, make_defaults);
    *count = BUILTIN_ENCODERS;
    return default_encoders;
}

const struct decoder_entry *codecs_decoders(const madrip_ctx *ctx,
                                            size_t *count)
{
    if (ctx && ctx->codecs) {
        *count = ctx->codecs->decoder_count;
        return ctx->codecs->decoders;
    }
    *count = BUILTIN_DECODERS;
    return builtin_decoders;
}

const struct encoder_entry *codecs_encoder(const madrip_ctx *ctx,
                                           const char *name)
{
    size_t n;
    const struct encoder_entry *e = codecs_encoders(ctx, &n);
    for (size_t i = 0; name && i < n; i++)
        if (strcmp(e[i].info.name, name) == 0)
            return &e[i];
    return NULL;
}

static const struct decoder_entry *decoder_named(const madrip_ctx *ctx,
                                                 const char *name)
{
    size_t n;
    const struct decoder_entry *d = codecs_decoders(ctx, &n);
    for (size_t i = 0; name && i < n; i++)
        if (strcmp(d[i].info.name, name) == 0)
            return &d[i];
    return NULL;
}

const struct decoder_entry *
codecs_recognise(const madrip_ctx *ctx, const unsigned char *head, size_t len)
{
    size_t n;
    const struct decoder_entry *d = codecs_decoders(ctx, &n);
    for (size_t i = 0; i < n; i++) {
        bool yes = d[i].cls ? d[i].cls->recognise(d[i].cls->data, head, len)
                            : d[i].recognise(head, len);
        if (yes)
            return &d[i];
    }
    return NULL;
}

void codecs_free(struct madrip_codecs *codecs)
{
    if (!codecs)
        return;
    free(codecs->encoders);
    free(codecs->decoders);
    free(codecs);
}

/* The context's own lists, copied from libmadrip's on its first change. */
static struct madrip_codecs *own(madrip_ctx *ctx, madrip_error *err)
{
    if (ctx->codecs)
        return ctx->codecs;
    struct madrip_codecs *c = calloc(1, sizeof(*c));
    size_t ne, nd;
    const struct encoder_entry *e = codecs_encoders(NULL, &ne);
    const struct decoder_entry *d = codecs_decoders(NULL, &nd);
    if (c) {
        c->encoders = malloc(ne * sizeof(*e));
        c->decoders = malloc(nd * sizeof(*d));
    }
    if (!c || !c->encoders || !c->decoders) {
        codecs_free(c);
        madrip_fail_memory(err);
        return NULL;
    }
    memcpy(c->encoders, e, ne * sizeof(*e));
    memcpy(c->decoders, d, nd * sizeof(*d));
    c->encoder_count = ne;
    c->decoder_count = nd;
    ctx->codecs = c;
    return c;
}

/* @size bytes of a program's @from into @to, its later fields zero. */
static void copy_info(void *to, size_t to_size, const void *from,
                      size_t from_size)
{
    memset(to, 0, to_size);
    memcpy(to, from, from_size < to_size ? from_size : to_size);
}

/* A name madrip can use in its options, files' names and logs. */
static bool good_name(const char *name)
{
    if (!name || !*name || strlen(name) > 32)
        return false;
    for (const char *p = name; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') ||
              *p == '-' || *p == '_'))
            return false;
    return true;
}

void madrip_encoder_class_init_sized(madrip_encoder_class *cls, size_t size)
{
    if (!cls || size < sizeof(cls->size))
        return;
    memset(cls, 0, size);
    cls->size = size;
}

void madrip_decoder_class_init_sized(madrip_decoder_class *cls, size_t size)
{
    if (!cls || size < sizeof(cls->size))
        return;
    memset(cls, 0, size);
    cls->size = size;
}

madrip_status madrip_ctx_add_encoder(madrip_ctx *ctx,
                                     const madrip_encoder_class *cls,
                                     madrip_error *err)
{
    /* The first version's fields, all of them there. */
    if (!ctx || !cls ||
        cls->size < offsetof(madrip_encoder_class, update_tags) +
                        sizeof(cls->update_tags) ||
        !cls->info ||
        cls->info->size < offsetof(madrip_encoder_info, library) +
                              sizeof(cls->info->library) ||
        !good_name(cls->info->name) || !cls->info->extension || !cls->open ||
        !cls->write || !cls->finish)
        return madrip_fail_arguments(err, __func__);
    struct encoder_entry entry;
    memset(&entry, 0, sizeof(entry));
    copy_info(&entry.info, sizeof(entry.info), cls->info, cls->info->size);
    entry.info.size = sizeof(entry.info);
    entry.info.available = true;
    if (!entry.info.description)
        entry.info.description = entry.info.name;
    if (!entry.info.options)
        entry.info.options = "";
    entry.cls = cls;

    struct madrip_codecs *c = own(ctx, err);
    if (!c)
        return MADRIP_ERR_NO_MEMORY;
    for (size_t i = 0; i < c->encoder_count; i++)
        if (strcmp(c->encoders[i].info.name, entry.info.name) == 0) {
            c->encoders[i] = entry;
            madrip_clear_error(err);
            return MADRIP_OK;
        }
    struct encoder_entry *more =
        realloc(c->encoders, (c->encoder_count + 1) * sizeof(*c->encoders));
    if (!more)
        return madrip_fail_memory(err);
    c->encoders = more;
    c->encoders[c->encoder_count++] = entry;
    madrip_clear_error(err);
    return MADRIP_OK;
}

madrip_status madrip_ctx_add_decoder(madrip_ctx *ctx,
                                     const madrip_decoder_class *cls,
                                     madrip_error *err)
{
    if (!ctx || !cls ||
        cls->size < offsetof(madrip_decoder_class, read_tags) +
                        sizeof(cls->read_tags) ||
        !cls->info ||
        cls->info->size < offsetof(madrip_decoder_info, library) +
                              sizeof(cls->info->library) ||
        !good_name(cls->info->name) || !cls->recognise ||
        (cls->info->lossless && (!cls->probe || !cls->read)))
        return madrip_fail_arguments(err, __func__);
    struct decoder_entry entry;
    memset(&entry, 0, sizeof(entry));
    copy_info(&entry.info, sizeof(entry.info), cls->info, cls->info->size);
    entry.info.size = sizeof(entry.info);
    entry.info.available = true;
    if (!entry.info.description)
        entry.info.description = entry.info.name;
    entry.builtin = DECODER_OTHER;
    entry.cls = cls;

    struct madrip_codecs *c = own(ctx, err);
    if (!c)
        return MADRIP_ERR_NO_MEMORY;
    for (size_t i = 0; i < c->decoder_count; i++)
        if (strcmp(c->decoders[i].info.name, entry.info.name) == 0) {
            c->decoders[i] = entry;
            madrip_clear_error(err);
            return MADRIP_OK;
        }
    struct decoder_entry *more =
        realloc(c->decoders, (c->decoder_count + 1) * sizeof(*c->decoders));
    if (!more)
        return madrip_fail_memory(err);
    c->decoders = more;
    c->decoders[c->decoder_count++] = entry;
    madrip_clear_error(err);
    return MADRIP_OK;
}

madrip_status madrip_ctx_remove_encoder(madrip_ctx *ctx, const char *name,
                                        madrip_error *err)
{
    if (!ctx || !name)
        return madrip_fail_arguments(err, __func__);
    if (!codecs_encoder(ctx, name))
        return madrip_fail(err, MADRIP_ERR_NOT_FOUND, MADRIP_E_UNKNOWN_FORMAT,
                           N_("unknown format \"%s\""), name);
    struct madrip_codecs *c = own(ctx, err);
    if (!c)
        return MADRIP_ERR_NO_MEMORY;
    for (size_t i = 0; i < c->encoder_count; i++)
        if (strcmp(c->encoders[i].info.name, name) == 0) {
            memmove(&c->encoders[i], &c->encoders[i + 1],
                    (c->encoder_count - i - 1) * sizeof(*c->encoders));
            c->encoder_count--;
            break;
        }
    madrip_clear_error(err);
    return MADRIP_OK;
}

madrip_status madrip_ctx_remove_decoder(madrip_ctx *ctx, const char *name,
                                        madrip_error *err)
{
    if (!ctx || !name)
        return madrip_fail_arguments(err, __func__);
    if (!decoder_named(ctx, name))
        return madrip_fail(err, MADRIP_ERR_NOT_FOUND, MADRIP_E_UNKNOWN_FORMAT,
                           N_("unknown format \"%s\""), name);
    struct madrip_codecs *c = own(ctx, err);
    if (!c)
        return MADRIP_ERR_NO_MEMORY;
    for (size_t i = 0; i < c->decoder_count; i++)
        if (strcmp(c->decoders[i].info.name, name) == 0) {
            memmove(&c->decoders[i], &c->decoders[i + 1],
                    (c->decoder_count - i - 1) * sizeof(*c->decoders));
            c->decoder_count--;
            break;
        }
    madrip_clear_error(err);
    return MADRIP_OK;
}

const madrip_encoder_info *madrip_encoder_get(const madrip_ctx *ctx,
                                              size_t index)
{
    size_t n;
    const struct encoder_entry *e = codecs_encoders(ctx, &n);
    return index < n ? &e[index].info : NULL;
}

const madrip_encoder_info *madrip_encoder_find(const madrip_ctx *ctx,
                                               const char *name)
{
    const struct encoder_entry *e = codecs_encoder(ctx, name);
    return e ? &e->info : NULL;
}

const madrip_decoder_info *madrip_decoder_get(const madrip_ctx *ctx,
                                              size_t index)
{
    size_t n;
    const struct decoder_entry *d = codecs_decoders(ctx, &n);
    return index < n ? &d[index].info : NULL;
}

const madrip_decoder_info *madrip_decoder_find(const madrip_ctx *ctx,
                                               const char *name)
{
    const struct decoder_entry *d = decoder_named(ctx, name);
    return d ? &d->info : NULL;
}

/* --------------------------------------------------------------------- */
/* What a program's encoder writes with                                  */

madrip_status madrip_error_set(madrip_error *err, madrip_status status,
                               madrip_code code, const char *fmt, ...)
{
    if (!err)
        return status;
    char text[sizeof(err->message)] = "";
    if (fmt) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(text, sizeof(text), fmt, ap);
        va_end(ap);
    }
    /* Its message is a program's, as it is: no translation of madrip's. */
    return madrip_fail(err, status, code, "%s", text);
}

madrip_status madrip_file_write(madrip_file *file, const unsigned char *data,
                                size_t size, madrip_error *err)
{
    if (!file || (!data && size))
        return madrip_fail_arguments(err, __func__);
    if (size && fwrite(data, 1, size, file->f) != size)
        return madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                                N_("%s: cannot write"), file->path);
    return MADRIP_OK;
}

madrip_status madrip_file_read(madrip_file *file, unsigned char *data,
                               size_t size, size_t *got, madrip_error *err)
{
    if (!file || !got || (!data && size))
        return madrip_fail_arguments(err, __func__);
    *got = 0;
    if (file->is_stdout)
        return madrip_fail(err, MADRIP_ERR_UNSUPPORTED, MADRIP_E_FILE_READ,
                           N_("%s: cannot read"), file->path);
    /* Between a write and a read, C wants a seek. */
    if (fseek(file->f, 0, SEEK_CUR) != 0)
        return madrip_fail(err, MADRIP_ERR_READ, MADRIP_E_FILE_READ,
                           N_("%s: cannot read"), file->path);
    *got = fread(data, 1, size, file->f);
    if (*got < size && ferror(file->f))
        return madrip_fail_file(err, MADRIP_ERR_READ, MADRIP_E_FILE_READ,
                                N_("%s: cannot read"), file->path);
    return MADRIP_OK;
}

madrip_status madrip_file_seek(madrip_file *file, int64_t offset,
                               madrip_error *err)
{
    if (!file || offset < 0)
        return madrip_fail_arguments(err, __func__);
    if (file->is_stdout || madrip_fseek64(file->f, offset, SEEK_SET) != 0)
        return madrip_fail(
            err, file->is_stdout ? MADRIP_ERR_UNSUPPORTED : MADRIP_ERR_WRITE,
            MADRIP_E_FILE_WRITE, N_("%s: cannot write"), file->path);
    return MADRIP_OK;
}

int64_t madrip_file_tell(madrip_file *file)
{
    return file && !file->is_stdout ? madrip_ftell64(file->f) : -1;
}

bool madrip_file_can_seek(const madrip_file *file)
{
    return file && !file->is_stdout;
}

const madrip_writer *madrip_file_writer(const madrip_file *file)
{
    return file ? file->writer : NULL;
}

const char *madrip_file_path(const madrip_file *file)
{
    return file ? file->path : NULL;
}
