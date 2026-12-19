/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * WavPack, lossless, with libwavpack: written through its block callback
 * into madrip's FILE, the first block written again at the end with the
 * length; tags an APEv2 tag at the end, with the item names MusicBrainz
 * Picard writes, and the cover as "Cover Art (Front)".  Read back through
 * its stream reader, for verify, resume and repair, and opened so for
 * new tags too.
 */

#include <stdlib.h>
#include <string.h>

#ifdef MADRIP_WAVPACK_SUBDIR
#include <wavpack/wavpack.h>
#else
#include <wavpack.h>
#endif

#include "encoder.h"
#include "md5.h"
#include "wvpack.h"
#include <madrip/core.h>
#include <madrip/encode.h>
#include <madrip/tags.h>

typedef struct wavpack_settings {
    long level; /* 0 fast, 1 normal, 2 high, 3 very high */
    long extra; /* 0 to 6 */
    bool md5;   /* the audio's MD5 stored, as wavpack -m and CUETools do */
} wavpack_settings;

static void wv_init(void *settings)
{
    wavpack_settings *s = settings;
    s->level = 2;
    s->extra = 0;
    s->md5 = true;
}

static madrip_status wv_set_option(void *settings, const char *name,
                                   const char *value, madrip_error *err)
{
    wavpack_settings *s = settings;
    if (strcmp(name, "level") == 0) {
        if (madrip_parse_int(value, 0, 3, &s->level))
            return MADRIP_OK;
        return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                           MADRIP_E_OPTION_RANGE,
                           N_("%s: %s is %d to %d, not \"%s\""), "wavpack",
                           "level", 0, 3, value);
    }
    if (strcmp(name, "extra") == 0) {
        if (madrip_parse_int(value, 0, 6, &s->extra))
            return MADRIP_OK;
        return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                           MADRIP_E_OPTION_RANGE,
                           N_("%s: %s is %d to %d, not \"%s\""), "wavpack",
                           "extra", 0, 6, value);
    }
    if (strcmp(name, "md5") == 0) {
        if (madrip_parse_bool(value, &s->md5))
            return MADRIP_OK;
        return madrip_fail(
            err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_E_OPTION_BOOL,
            N_("%s: %s is true or false, not \"%s\""), "wavpack", "md5", value);
    }
    return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                       MADRIP_E_OPTION_UNKNOWN, N_("%s has no option \"%s\""),
                       "wavpack", name);
}

/* --------------------------------------------------------------------- */
/* Tags: APEv2, as Picard names them                                     */

static const struct {
    const char *key;
    const char *item;
} ape_names[] = {
    {"TITLE", "Title"},
    {"ARTIST", "Artist"},
    {"ALBUM", "Album"},
    {"ALBUMARTIST", "Album Artist"},
    {"DATE", "Year"},
    {"GENRE", "Genre"},
    {"COMPOSER", "Composer"},
    {"COMMENT", "Comment"},
    {"COPYRIGHT", "Copyright"},
    {"ENCODEDBY", "EncodedBy"},
    {"LANGUAGE", "Language"},
    {"ISRC", "ISRC"},
    {"BARCODE", "Barcode"},
    {"CATALOGNUMBER", "CatalogNumber"},
    {"DISCSUBTITLE", "DiscSubtitle"},
    {"REMIXER", "MixArtist"},
    {"WEBSITE", "Weblink"},
    {"BPM", "BPM"},
    {"RELEASESTATUS", "MUSICBRAINZ_ALBUMSTATUS"},
    {"RELEASETYPE", "MUSICBRAINZ_ALBUMTYPE"},
};

/* Its item's name: Picard's, or the key itself; NULL if APEv2 cannot
 * have it (keys are 2 to 255 printable ASCII characters). */
static const char *ape_item(const char *key)
{
    for (size_t i = 0; i < sizeof(ape_names) / sizeof(ape_names[0]); i++)
        if (strcmp(key, ape_names[i].key) == 0)
            return ape_names[i].item;
    size_t n = strlen(key);
    if (n < 2 || n > 255)
        return NULL;
    for (const char *c = key; *c; c++)
        if (*c < 0x20 || *c > 0x7e)
            return NULL;
    if (strcmp(key, "ID3") == 0 || strcmp(key, "TAG") == 0 ||
        strcmp(key, "OggS") == 0 || strcmp(key, "MP+") == 0)
        return NULL;
    return key;
}

/* Every value of @key, NUL-separated (APEv2's several values), into a
 * new string; *@len its length; NULL if none. */
static char *joined(const madrip_tags *tags, const char *key, size_t *len)
{
    const char *k, *v;
    size_t n = 0;
    bool any = false;
    for (size_t i = 0; madrip_tags_at(tags, i, &k, &v); i++)
        if (strcmp(k, key) == 0 && *v) {
            n += strlen(v) + (any ? 1 : 0);
            any = true;
        }
    if (!any)
        return NULL;
    char *out = malloc(n + 1);
    if (!out)
        return NULL;
    size_t at = 0;
    for (size_t i = 0; madrip_tags_at(tags, i, &k, &v); i++)
        if (strcmp(k, key) == 0 && *v) {
            if (at)
                out[at++] = '\0';
            memcpy(out + at, v, strlen(v));
            at += strlen(v);
        }
    out[at] = '\0';
    *len = n;
    return out;
}

static bool seen_before(const madrip_tags *tags, size_t index, const char *key)
{
    const char *k, *v;
    for (size_t i = 0; i < index && madrip_tags_at(tags, i, &k, &v); i++)
        if (strcmp(k, key) == 0)
            return true;
    return false;
}

/* "Track" or "Disc": "n/total", or "n". */
static bool put_count(WavpackContext *wpc, const madrip_tags *tags,
                      const char *item, const char *number, const char *total)
{
    const char *n = madrip_tags_get(tags, number);
    const char *t = madrip_tags_get(tags, total);
    if (!n || !*n)
        return true;
    char v[64];
    if (t && *t)
        snprintf(v, sizeof(v), "%s/%s", n, t);
    else
        snprintf(v, sizeof(v), "%s", n);
    return WavpackAppendTagItem(wpc, item, v, (int)strlen(v)) != 0;
}

/* @tags and @picture as items of @wpc's tag; false if libwavpack refused
 * one, or out of memory. */
static bool put_tags(WavpackContext *wpc, const madrip_tags *tags,
                     const madrip_picture *picture)
{
    bool ok = true;
    if (tags) {
        ok = put_count(wpc, tags, "Track", "TRACKNUMBER", "TRACKTOTAL") &&
             put_count(wpc, tags, "Disc", "DISCNUMBER", "DISCTOTAL");
        const char *k, *v;
        for (size_t i = 0; ok && madrip_tags_at(tags, i, &k, &v); i++) {
            if (strcmp(k, "TRACKNUMBER") == 0 || strcmp(k, "TRACKTOTAL") == 0 ||
                strcmp(k, "DISCNUMBER") == 0 || strcmp(k, "DISCTOTAL") == 0 ||
                seen_before(tags, i, k))
                continue;
            const char *item = ape_item(k);
            size_t len = 0;
            char *value = item ? joined(tags, k, &len) : NULL;
            if (value && len <= INT32_MAX)
                ok = WavpackAppendTagItem(wpc, item, value, (int)len) != 0;
            free(value);
        }
    }
    if (ok && picture && picture->size && picture->size < (1u << 30)) {
        const char *name =
            strcmp(picture->mime, "image/png") == 0 ? "cover.png" : "cover.jpg";
        size_t n = strlen(name) + 1 + picture->size;
        char *value = malloc(n);
        if (!value)
            return false;
        memcpy(value, name, strlen(name) + 1);
        memcpy(value + strlen(name) + 1, picture->data, picture->size);
        ok = WavpackAppendBinaryTagItem(wpc, "Cover Art (Front)", value,
                                        (int)n) != 0;
        free(value);
    }
    return ok;
}

/* --------------------------------------------------------------------- */
/* Writing                                                               */

typedef struct wv_stream {
    FILE *file;
    WavpackContext *wpc;
    madrip_tags *tags;
    unsigned char *cover;
    madrip_picture picture;
    unsigned char *first; /* the first block, to be written again */
    int32_t first_size;
    uint64_t frames_expected, frames_written;
    bool md5;
    madrip_md5 hash; /* of the samples as a WAV file has them */
    bool failed;
    int32_t buf[2 * 4096];
} wv_stream;

static int block_out(void *id, void *data, int32_t bcount)
{
    wv_stream *s = id;
    if (!s->first && bcount > 0) {
        if (!(s->first = malloc((size_t)bcount))) {
            s->failed = true;
            return 0;
        }
        memcpy(s->first, data, (size_t)bcount);
        s->first_size = bcount;
    }
    if (fwrite(data, 1, (size_t)bcount, s->file) != (size_t)bcount)
        s->failed = true;
    return !s->failed;
}

static madrip_status wv_error(madrip_error *err, WavpackContext *wpc,
                              const char *what)
{
    const char *why = wpc ? WavpackGetErrorMessage(wpc) : NULL;
    return madrip_set_error(err, MADRIP_ERR_WRITE, "wavpack: %s%s%s", what,
                            why && *why ? ": " : "", why ? why : "");
}

static madrip_status wv_open(void *stream, const void *settings, FILE *file,
                             const madrip_tags *tags,
                             const madrip_picture *picture, uint64_t frames,
                             madrip_error *err)
{
    wv_stream *s = stream;
    const wavpack_settings *cfg = settings;
    s->file = file;
    s->frames_expected = frames;
    if (tags && !(s->tags = madrip_tags_copy(tags, NULL)))
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    if (picture && picture->size) {
        if (!(s->cover = malloc(picture->size)))
            return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
        memcpy(s->cover, picture->data, picture->size);
        s->picture = *picture;
        s->picture.data = s->cover;
    }
    if (!(s->wpc = WavpackOpenFileOutput(block_out, s, NULL)))
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    WavpackConfig c;
    memset(&c, 0, sizeof(c));
    c.bits_per_sample = MADRIP_BITS_PER_SAMPLE;
    c.bytes_per_sample = 2;
    c.num_channels = MADRIP_CHANNELS;
    c.channel_mask = 3; /* front left and right */
    c.sample_rate = MADRIP_SAMPLE_RATE;
    static const int level_flags[] = {CONFIG_FAST_FLAG, 0, CONFIG_HIGH_FLAG,
                                      CONFIG_HIGH_FLAG | CONFIG_VERY_HIGH_FLAG};
    c.flags = level_flags[cfg ? cfg->level : 2];
    if (cfg && cfg->extra) {
        c.flags |= CONFIG_EXTRA_MODE;
        c.xmode = (int)cfg->extra;
    }
    if ((s->md5 = !cfg || cfg->md5)) {
        c.flags |= CONFIG_MD5_CHECKSUM;
        madrip_md5_init(&s->hash);
    }
    if (!WavpackSetConfiguration64(s->wpc, &c, frames ? (int64_t)frames : -1,
                                   NULL) ||
        !WavpackPackInit(s->wpc))
        return wv_error(err, s->wpc, "cannot start the encoder");
    return MADRIP_OK;
}

static madrip_status wv_write(void *stream, const int16_t *samples,
                              size_t frames, madrip_error *err)
{
    wv_stream *s = stream;
    if (s->md5)
        madrip_md5_samples(&s->hash, samples, frames * 2);
    while (frames) {
        size_t n = frames < 4096 ? frames : 4096;
        for (size_t i = 0; i < n * 2; i++)
            s->buf[i] = samples[i];
        if (!WavpackPackSamples(s->wpc, s->buf, (uint32_t)n) || s->failed)
            return wv_error(err, s->wpc, "cannot encode");
        s->frames_written += n;
        samples += n * 2;
        frames -= n;
    }
    return MADRIP_OK;
}

static madrip_status wv_finish(void *stream, madrip_error *err)
{
    wv_stream *s = stream;
    if (!WavpackFlushSamples(s->wpc) || s->failed)
        return wv_error(err, s->wpc, "cannot encode");
    /* The MD5 in a block of its own after the audio, as wavpack -m puts
     * it: the samples' little-endian bytes, as WavPack and CUETools hash
     * them. */
    if (s->md5) {
        unsigned char digest[16];
        madrip_md5_final(&s->hash, digest);
        if (!WavpackStoreMD5Sum(s->wpc, digest) ||
            !WavpackFlushSamples(s->wpc) || s->failed)
            return wv_error(err, s->wpc, "cannot write the MD5");
    }
    bool tagged = (s->tags && madrip_tags_count(s->tags)) || s->cover;
    if (tagged && (!put_tags(s->wpc, s->tags, s->cover ? &s->picture : NULL) ||
                   !WavpackWriteTag(s->wpc) || s->failed))
        return wv_error(err, s->wpc, "cannot write the tags");
    /* The length, in the first block, if it was not known or not right. */
    if (s->first && s->frames_written != s->frames_expected) {
        WavpackUpdateNumSamples(s->wpc, s->first);
        int64_t end = madrip_ftell64(s->file);
        if (!madrip_file_seekable(s->file) || end < 0 ||
            madrip_fseek64(s->file, 0, SEEK_SET) != 0 ||
            fwrite(s->first, 1, (size_t)s->first_size, s->file) !=
                (size_t)s->first_size ||
            madrip_fseek64(s->file, end, SEEK_SET) != 0)
            return madrip_set_error(err, MADRIP_ERR_WRITE,
                                    "wavpack: the first block gives the "
                                    "wrong length, and the output cannot "
                                    "be rewound to fix it");
    }
    return MADRIP_OK;
}

static void wv_close(void *stream)
{
    wv_stream *s = stream;
    if (s->wpc)
        WavpackCloseFile(s->wpc);
    madrip_tags_free(s->tags);
    free(s->cover);
    free(s->first);
}

/* --------------------------------------------------------------------- */
/* Reading, and editing the tags                                         */

/* libwavpack's stream reader on a FILE, reading and writing it. */
typedef struct wv_file {
    FILE *f;
    int last; /* 'r' or 'w': stdio wants a seek or flush between them */
} wv_file;

static void switch_to(wv_file *w, int op)
{
    if (w->last == 'w' && op == 'r')
        fflush(w->f);
    else if (w->last == 'r' && op == 'w')
        madrip_fseek64(w->f, madrip_ftell64(w->f), SEEK_SET);
    w->last = op;
}

static int32_t r_read(void *id, void *data, int32_t n)
{
    wv_file *w = id;
    switch_to(w, 'r');
    return (int32_t)fread(data, 1, (size_t)n, w->f);
}

static int32_t r_write(void *id, void *data, int32_t n)
{
    wv_file *w = id;
    switch_to(w, 'w');
    return (int32_t)fwrite(data, 1, (size_t)n, w->f);
}

static int64_t r_get_pos(void *id)
{
    wv_file *w = id;
    return madrip_ftell64(w->f);
}

static int r_set_pos_abs(void *id, int64_t pos)
{
    wv_file *w = id;
    w->last = 0;
    return madrip_fseek64(w->f, pos, SEEK_SET);
}

static int r_set_pos_rel(void *id, int64_t delta, int mode)
{
    wv_file *w = id;
    w->last = 0;
    return madrip_fseek64(w->f, delta, mode);
}

static int r_push_back(void *id, int c)
{
    wv_file *w = id;
    return ungetc(c, w->f);
}

static int64_t r_length(void *id)
{
    wv_file *w = id;
    int64_t at = madrip_ftell64(w->f), end = -1;
    if (at >= 0 && madrip_fseek64(w->f, 0, SEEK_END) == 0)
        end = madrip_ftell64(w->f);
    if (at >= 0)
        madrip_fseek64(w->f, at, SEEK_SET);
    w->last = 0;
    return end;
}

static int r_can_seek(void *id)
{
    (void)id;
    return 1;
}

static int r_truncate(void *id)
{
    wv_file *w = id;
    int64_t at = madrip_ftell64(w->f);
    w->last = 0;
    return at < 0 ? -1 : madrip_ftruncate64(w->f, at);
}

static WavpackStreamReader64 reader = {
    r_read,      r_write,  r_get_pos,  r_set_pos_abs, r_set_pos_rel,
    r_push_back, r_length, r_can_seek, r_truncate,    NULL,
};

typedef struct wv_in {
    wv_file file;
    WavpackContext *wpc;
} wv_in;

static void in_close(wv_in *in)
{
    if (in->wpc)
        WavpackCloseFile(in->wpc);
    if (in->file.f)
        fclose(in->file.f);
}

/* @path opened (@mode "rb" or "r+b") with libwavpack's @flags. */
static madrip_status in_open(wv_in *in, const char *path, const char *mode,
                             int flags, madrip_error *err)
{
    memset(in, 0, sizeof(*in));
    if (!(in->file.f = madrip_fopen(path, mode)))
        return madrip_fail_file(err, MADRIP_ERR_OPEN, MADRIP_E_FILE_OPEN,
                                N_("%s: cannot open"), path);
    char why[80] = "";
    if (!(in->wpc = WavpackOpenFileInputEx64(&reader, &in->file, NULL, why,
                                             flags, 0)))
        return madrip_set_error(err, MADRIP_ERR_PARSE,
                                "%s: not a WavPack file madrip can read%s%s",
                                path, *why ? ": " : "", why);
    return MADRIP_OK;
}

/* Checked to be lossless CD audio; *@frames its length. */
static madrip_status in_check(wv_in *in, const char *path, uint64_t *frames,
                              madrip_error *err)
{
    int mode = WavpackGetMode(in->wpc);
    if (!(mode & MODE_LOSSLESS))
        return madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                                "%s: lossy WavPack (hybrid, without its "
                                "correction file): not the disc's audio",
                                path);
    if ((mode & MODE_FLOAT) || WavpackGetNumChannels(in->wpc) != 2 ||
        WavpackGetBitsPerSample(in->wpc) != 16 ||
        WavpackGetSampleRate(in->wpc) != MADRIP_SAMPLE_RATE)
        return madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                                "%s: not CD audio (16-bit stereo at "
                                "44100 Hz)",
                                path);
    int64_t n = WavpackGetNumSamples64(in->wpc);
    if (n < 0)
        return madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                                "%s: a WavPack file that does not say how "
                                "long it is",
                                path);
    *frames = (uint64_t)n;
    return MADRIP_OK;
}

madrip_status madrip_wavpack_probe(const char *path, uint64_t *frames,
                                   madrip_error *err)
{
    wv_in in;
    madrip_status st = in_open(&in, path, "rb", 0, err);
    if (st == MADRIP_OK)
        st = in_check(&in, path, frames, err);
    in_close(&in);
    return st;
}

madrip_status madrip_wavpack_read(const char *path, madrip_pcm_sink sink,
                                  void *opaque, madrip_error *err)
{
    wv_in in;
    uint64_t frames = 0, got = 0;
    madrip_status st = in_open(&in, path, "rb", 0, err);
    if (st == MADRIP_OK)
        st = in_check(&in, path, &frames, err);
    enum { CHUNK = 4096 };
    int32_t *buf = st == MADRIP_OK ? malloc(CHUNK * 2 * sizeof(int32_t)) : NULL;
    int16_t *pcm = buf ? malloc(CHUNK * 2 * sizeof(int16_t)) : NULL;
    madrip_md5 hash;
    madrip_md5_init(&hash);
    if (st == MADRIP_OK && !pcm)
        st = madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    while (st == MADRIP_OK) {
        uint32_t n = WavpackUnpackSamples(in.wpc, buf, CHUNK);
        if (!n)
            break;
        for (size_t i = 0; i < (size_t)n * 2; i++)
            pcm[i] = (int16_t)buf[i];
        madrip_md5_samples(&hash, pcm, (size_t)n * 2);
        got += n;
        st = madrip_pcm_feed(sink, opaque, pcm, n, err);
    }
    if (st == MADRIP_OK && (got != frames || WavpackGetNumErrors(in.wpc)))
        st = madrip_set_error(err, MADRIP_ERR_PARSE,
                              "%s: cut short, or damaged (a block's "
                              "checksum is wrong)",
                              path);
    unsigned char stored[16], digest[16];
    if (st == MADRIP_OK && WavpackGetMD5Sum(in.wpc, stored)) {
        madrip_md5_final(&hash, digest);
        if (memcmp(stored, digest, 16) != 0)
            st = madrip_set_error(err, MADRIP_ERR_PARSE,
                                  "%s: its audio is not what its MD5 says: "
                                  "the file is damaged",
                                  path);
    }
    free(buf);
    free(pcm);
    in_close(&in);
    return st;
}

madrip_status madrip_wavpack_settings_of(const char *path, void *settings,
                                         madrip_error *err)
{
    wavpack_settings *s = settings;
    wv_in in;
    madrip_status st = in_open(&in, path, "rb", 0, err);
    if (st == MADRIP_OK) {
        int mode = WavpackGetMode(in.wpc);
        s->level = mode & MODE_FAST        ? 0
                   : mode & MODE_VERY_HIGH ? 3
                   : mode & MODE_HIGH      ? 2
                                           : 1;
        s->extra = mode & MODE_EXTRA ? (mode & MODE_XMODE) >> 12 : 0;
        if (s->extra > 6)
            s->extra = 6;
    }
    in_close(&in);
    return st;
}

/* Every item's name, text (@binary false) or binary, to delete. */
static char **item_names(WavpackContext *wpc, bool binary, int *count)
{
    int n =
        binary ? WavpackGetNumBinaryTagItems(wpc) : WavpackGetNumTagItems(wpc);
    char **names = calloc((size_t)(n > 0 ? n : 1), sizeof(char *));
    if (!names)
        return NULL;
    for (int i = 0; i < n; i++) {
        int len = binary ? WavpackGetBinaryTagItemIndexed(wpc, i, NULL, 0)
                         : WavpackGetTagItemIndexed(wpc, i, NULL, 0);
        if (len <= 0 || !(names[i] = malloc((size_t)len + 1)))
            continue;
        if (binary)
            WavpackGetBinaryTagItemIndexed(wpc, i, names[i], len + 1);
        else
            WavpackGetTagItemIndexed(wpc, i, names[i], len + 1);
    }
    *count = n > 0 ? n : 0;
    return names;
}

/* A finished file's tag replaced: every item gone, @tags's and
 * @picture's in their place. */
static madrip_status wv_update_tags(const void *settings, const char *path,
                                    const madrip_tags *tags,
                                    const madrip_picture *picture,
                                    madrip_error *err)
{
    (void)settings;
    wv_in in;
    madrip_status st =
        in_open(&in, path, "r+b", OPEN_TAGS | OPEN_EDIT_TAGS, err);
    for (int binary = 0; st == MADRIP_OK && binary < 2; binary++) {
        int n = 0;
        char **names = item_names(in.wpc, binary, &n);
        if (!names) {
            st = madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
            break;
        }
        for (int i = 0; i < n; i++) {
            if (names[i])
                WavpackDeleteTagItem(in.wpc, names[i]);
            free(names[i]);
        }
        free(names);
    }
    if (st == MADRIP_OK &&
        (!put_tags(in.wpc, tags, picture) || !WavpackWriteTag(in.wpc)))
        st = madrip_set_error(err, MADRIP_ERR_WRITE,
                              "%s: cannot write the tags: %s", path,
                              WavpackGetErrorMessage(in.wpc));
    if (st == MADRIP_OK && fflush(in.file.f) != 0)
        st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                              N_("%s: cannot write"), path);
    in_close(&in);
    return st;
}

static uint32_t le32(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
           (uint32_t)p[3] << 24;
}

madrip_status madrip_wavpack_copy_tags(const char *from_path, FILE *to,
                                       const char *to_path, madrip_error *err)
{
    FILE *f = madrip_fopen(from_path, "rb");
    if (!f)
        return madrip_fail_file(err, MADRIP_ERR_OPEN, MADRIP_E_FILE_OPEN,
                                N_("%s: cannot open"), from_path);
    madrip_status st = MADRIP_OK;
    int64_t size = -1, start, end;
    unsigned char b[128];
    if (madrip_fseek64(f, 0, SEEK_END) != 0 || (size = madrip_ftell64(f)) < 0)
        st = madrip_set_error(err, MADRIP_ERR_READ, "%s: cannot seek",
                              from_path);
    /* An ID3v1 tag last, and an APEv2 tag before it, with its footer
     * and perhaps a header. */
    start = end = size;
    if (st == MADRIP_OK && size >= 128 &&
        madrip_fseek64(f, size - 128, SEEK_SET) == 0 &&
        fread(b, 1, 128, f) == 128 && memcmp(b, "TAG", 3) == 0)
        start = end - 128;
    if (st == MADRIP_OK && start >= 32 &&
        madrip_fseek64(f, start - 32, SEEK_SET) == 0 &&
        fread(b, 1, 32, f) == 32 && memcmp(b, "APETAGEX", 8) == 0) {
        int64_t n = le32(b + 12) + (le32(b + 20) & 0x80000000u ? 32 : 0);
        if (n > start)
            st = madrip_set_error(err, MADRIP_ERR_PARSE,
                                  "%s: its APEv2 tag is damaged", from_path);
        else
            start -= n;
    }
    if (st == MADRIP_OK && start < end) {
        size_t n = (size_t)(end - start);
        unsigned char *tag = malloc(n);
        if (!tag)
            st = madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
        else if (madrip_fseek64(f, start, SEEK_SET) != 0 ||
                 fread(tag, 1, n, f) != n)
            st = madrip_set_error(err, MADRIP_ERR_READ, "%s: cannot read",
                                  from_path);
        else if (madrip_fseek64(to, 0, SEEK_END) != 0 ||
                 fwrite(tag, 1, n, to) != n || fflush(to) != 0)
            st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                                  N_("%s: cannot write"), to_path);
        free(tag);
    }
    fclose(f);
    return st;
}

const madrip_encoder madrip_encoder_wavpack = {
    .info = {MADRIP_INFO_WAVPACK, .available = true},
    .settings_size = sizeof(wavpack_settings),
    .init = wv_init,
    .set_option = wv_set_option,
    .stream_size = sizeof(wv_stream),
    .open = wv_open,
    .write = wv_write,
    .finish = wv_finish,
    .close = wv_close,
    .update_tags = wv_update_tags,
};
