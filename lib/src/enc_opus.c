/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Ogg Opus, with libopusenc, which resamples to Opus's 48 kHz and writes
 * the pre-skip and the end so that players play it gapless.
 *
 * Tags are Vorbis comments, but ReplayGain is Opus's own (RFC 7845):
 * R128_TRACK_GAIN and R128_ALBUM_GAIN, a gain in 1/256 dB to reach
 * -23 LUFS, which is ReplayGain 2.0's (to -18 LUFS) less 5 dB; no peaks.
 *
 * The comment header is written with padding, so that tags added later
 * (the album's gain, when the album is done) replace it in place: the
 * same pages, the same size, their checksums made again.  When they do
 * not fit, the file is written again with the header on new pages, and
 * every page after numbered again.
 */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <opusenc.h>

#include "bytes.h"
#include "encoder.h"
#include <madrip/core.h>
#include <madrip/tags.h>
#include <madrip/encode.h>

typedef struct opus_settings {
    long bitrate; /* kbit/s */
    long complexity;
    bool vbr;
    long padding;
} opus_settings;

static void opus_init(void *settings)
{
    opus_settings *s = settings;
    s->bitrate = 160;
    s->complexity = 10;
    s->vbr = true;
    s->padding = 4096;
}

static madrip_status opus_set_option(void *settings, const char *name,
                                     const char *value, madrip_error *err)
{
    opus_settings *s = settings;
    if (strcmp(name, "bitrate") == 0) {
        if (madrip_parse_int(value, 6, 510, &s->bitrate))
            return MADRIP_OK;
        return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                           MADRIP_E_OPTION_RANGE,
                           N_("%s: %s is %d to %d, not \"%s\""), "opus",
                           "bitrate", 6, 510, value);
    }
    if (strcmp(name, "complexity") == 0) {
        if (madrip_parse_int(value, 0, 10, &s->complexity))
            return MADRIP_OK;
        return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                           MADRIP_E_OPTION_RANGE,
                           N_("%s: %s is %d to %d, not \"%s\""), "opus",
                           "complexity", 0, 10, value);
    }
    if (strcmp(name, "vbr") == 0) {
        if (madrip_parse_bool(value, &s->vbr))
            return MADRIP_OK;
        return madrip_fail(
            err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_E_OPTION_BOOL,
            N_("%s: %s is true or false, not \"%s\""), "opus", "vbr", value);
    }
    if (strcmp(name, "padding") == 0) {
        if (madrip_parse_int(value, 0, 1 << 20, &s->padding))
            return MADRIP_OK;
        return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                           MADRIP_E_OPTION_RANGE,
                           N_("%s: %s is %d to %d, not \"%s\""), "opus",
                           "padding", 0, 1048576, value);
    }
    return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                       MADRIP_E_OPTION_UNKNOWN, N_("%s has no option \"%s\""),
                       "opus", name);
}

/* --------------------------------------------------------------------- */
/* Tags                                                                   */

/* Each comment @tags makes, to @add: as they are, but ReplayGain, which
 * is Opus's R128 gains.  False if @add fails. */
static bool each_comment(const madrip_tags *tags,
                         bool (*add)(void *opaque, const char *key,
                                     const char *value),
                         void *opaque)
{
    const char *key, *value;
    for (size_t i = 0; madrip_tags_at(tags, i, &key, &value); i++) {
        bool track = strcmp(key, "REPLAYGAIN_TRACK_GAIN") == 0;
        bool album = strcmp(key, "REPLAYGAIN_ALBUM_GAIN") == 0;
        if (track || album) {
            const char *end;
            double gain = madrip_parse_fixed(value, &end);
            if (end == value)
                continue;
            /* To -23 LUFS from ReplayGain 2.0's -18, in Q7.8. */
            double q = floor((gain - 5.0) * 256.0 + 0.5);
            q = q < -32768 ? -32768 : q > 32767 ? 32767 : q;
            char r128[16];
            snprintf(r128, sizeof(r128), "%d", (int)q);
            if (!add(opaque, track ? "R128_TRACK_GAIN" : "R128_ALBUM_GAIN",
                     r128))
                return false;
            continue;
        }
        if (strncmp(key, "REPLAYGAIN_", 11) == 0)
            continue; /* peaks and the reference: not Opus's */
        if (!add(opaque, key, value))
            return false;
    }
    return true;
}

static bool add_to_comments(void *opaque, const char *key, const char *value)
{
    return ope_comments_add(opaque, key, value) == OPE_OK;
}

/* --------------------------------------------------------------------- */
/* Encoding                                                               */

typedef struct opus_stream {
    OggOpusComments *comments;
    OggOpusEnc *enc;
    FILE *file;
    bool write_failed;
} opus_stream;

static int write_cb(void *user_data, const unsigned char *ptr, opus_int32 len)
{
    opus_stream *s = user_data;
    if (len > 0 && fwrite(ptr, 1, (size_t)len, s->file) != (size_t)len) {
        s->write_failed = true;
        return 1;
    }
    return 0;
}

static int close_cb(void *user_data)
{
    (void)user_data; /* the writer closes the file */
    return 0;
}

/* libopusenc's @code, for @what it was doing: libopusenc's own English,
 * which says what went wrong, as madrip's message does not. */
static madrip_status ope_failed(const char *what, int code, madrip_error *err)
{
    (void)what;
    return madrip_fail(err, MADRIP_ERR_WRITE, MADRIP_E_ENCODER_SAYS,
                       N_("%s: cannot encode (%s)"), "opus",
                       ope_strerror(code));
}

static madrip_status opus_open(void *stream, const void *settings, FILE *file,
                               const madrip_tags *tags,
                               const madrip_picture *picture, uint64_t frames,
                               madrip_error *err)
{
    opus_stream *s = stream;
    const opus_settings *cfg = settings;
    (void)frames;
    s->file = file;

    if (!(s->comments = ope_comments_create()))
        return madrip_fail_memory(err);
    if (tags && !each_comment(tags, add_to_comments, s->comments))
        return madrip_fail_memory(err);
    /* The front cover: libopusenc makes the METADATA_BLOCK_PICTURE. */
    if (picture && picture->size) {
        int r = ope_comments_add_picture_from_memory(
            s->comments, (const char *)picture->data, picture->size, 3, NULL);
        if (r != OPE_OK)
            return ope_failed("the picture", r, err);
    }

    static const OpusEncCallbacks callbacks = {write_cb, close_cb};
    int error = OPE_OK;
    s->enc = ope_encoder_create_callbacks(&callbacks, s, s->comments,
                                          MADRIP_SAMPLE_RATE, MADRIP_CHANNELS,
                                          0, &error);
    if (!s->enc)
        return ope_failed("cannot start", error, err);
    int r;
    if ((r = ope_encoder_ctl(
             s->enc, OPUS_SET_BITRATE((opus_int32)(cfg->bitrate * 1000)))) !=
            OPE_OK ||
        (r = ope_encoder_ctl(
             s->enc, OPUS_SET_COMPLEXITY((opus_int32)cfg->complexity))) !=
            OPE_OK ||
        (r = ope_encoder_ctl(s->enc, OPUS_SET_VBR(cfg->vbr ? 1 : 0))) !=
            OPE_OK ||
        (r = ope_encoder_ctl(s->enc, OPE_SET_COMMENT_PADDING(
                                         (opus_int32)cfg->padding))) != OPE_OK)
        return ope_failed("the settings", r, err);
    return MADRIP_OK;
}

static madrip_status opus_write(void *stream, const int16_t *samples,
                                size_t frames, madrip_error *err)
{
    opus_stream *s = stream;
    while (frames) {
        int n = frames > 65536 ? 65536 : (int)frames;
        int r = ope_encoder_write(s->enc, samples, n);
        if (s->write_failed)
            return madrip_fail(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                               N_("%s: cannot write"), "opus");
        if (r != OPE_OK)
            return ope_failed("cannot encode", r, err);
        samples += (size_t)n * MADRIP_CHANNELS;
        frames -= (size_t)n;
    }
    return MADRIP_OK;
}

static madrip_status opus_finish(void *stream, madrip_error *err)
{
    opus_stream *s = stream;
    int r = ope_encoder_drain(s->enc);
    if (s->write_failed)
        return madrip_fail(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                           N_("%s: cannot write"), "opus");
    if (r != OPE_OK)
        return ope_failed("cannot finish", r, err);
    return MADRIP_OK;
}

static void opus_close(void *stream)
{
    opus_stream *s = stream;
    if (s->enc)
        ope_encoder_destroy(s->enc);
    if (s->comments)
        ope_comments_destroy(s->comments);
}

/* --------------------------------------------------------------------- */
/* Ogg pages, for tags written afterwards                                 */

typedef struct ogg_page {
    size_t at;          /* where it starts in the file */
    size_t header_size; /* 27 + its segments */
    size_t body_size;
    bool ends_packet;   /* its last segment is under 255 */
} ogg_page;

/* The page at @at of @d, or false if there is none whole. */
static bool read_page(const unsigned char *d, size_t n, size_t at, ogg_page *p)
{
    if (at > n || n - at < 27 || memcmp(d + at, "OggS", 4) != 0 ||
        d[at + 4] != 0)
        return false;
    size_t segments = d[at + 26];
    if (n - at < 27 + segments)
        return false;
    size_t body = 0;
    for (size_t i = 0; i < segments; i++)
        body += d[at + 27 + i];
    p->at = at;
    p->header_size = 27 + segments;
    p->body_size = body;
    p->ends_packet = segments && d[at + 27 + segments - 1] < 255;
    return n - at - p->header_size >= body;
}

/* Ogg's CRC: polynomial 0x04c11db7, not reflected, from 0. */
static uint32_t ogg_crc(const unsigned char *p, size_t n)
{
    uint32_t crc = 0;
    for (size_t i = 0; i < n; i++) {
        crc ^= (uint32_t)p[i] << 24;
        for (int k = 0; k < 8; k++)
            crc = crc & 0x80000000u ? (crc << 1) ^ 0x04c11db7u : crc << 1;
    }
    return crc;
}

static void put32(unsigned char *p, uint32_t v)
{
    for (int i = 0; i < 4; i++)
        p[i] = (unsigned char)(v >> (8 * i));
}

static uint32_t get32(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
           (uint32_t)p[3] << 24;
}

/* A page's checksum, made again: over the page with the field zero. */
static void set_crc(unsigned char *page, size_t size)
{
    put32(page + 22, 0);
    put32(page + 22, ogg_crc(page, size));
}

static void put_le32(madrip_bytes *b, uint32_t v)
{
    unsigned char q[4];
    put32(q, v);
    madrip_bytes_put(b, q, 4);
}

struct packet_build {
    madrip_bytes *b;
    uint32_t count;
};

static bool add_to_packet(void *opaque, const char *key, const char *value)
{
    struct packet_build *pb = opaque;
    size_t kl = strlen(key), vl = strlen(value);
    if (kl + vl + 1 > 0xFFFFFFFFu)
        return false;
    put_le32(pb->b, (uint32_t)(kl + 1 + vl));
    madrip_bytes_put(pb->b, key, kl);
    madrip_bytes_put(pb->b, "=", 1);
    madrip_bytes_put(pb->b, value, vl);
    pb->count++;
    return !pb->b->failed;
}

/* A comment header: @old's vendor and pictures (cover art is not in the
 * tags), @tags' comments, then zeros to @size if it is more. */
static bool build_comments(const unsigned char *old, size_t old_size,
                           const madrip_tags *tags, size_t size,
                           madrip_bytes *out)
{
    if (old_size < 16 || memcmp(old, "OpusTags", 8) != 0)
        return false;
    uint32_t vendor = get32(old + 8);
    if (vendor > old_size - 16)
        return false;
    madrip_bytes_put(out, old, 12 + vendor); /* the magic and the vendor */
    size_t count_at = out->len;
    put_le32(out, 0);

    struct packet_build pb = {out, 0};
    /* The pictures the file has. */
    size_t at = 12 + vendor;
    uint32_t n = get32(old + at);
    at += 4;
    for (uint32_t i = 0; i < n; i++) {
        if (old_size - at < 4)
            return false;
        uint32_t len = get32(old + at);
        if (len > old_size - at - 4)
            return false;
        const char *c = (const char *)old + at + 4;
        static const char picture[] = "METADATA_BLOCK_PICTURE=";
        if (len >= sizeof(picture) - 1) {
            bool is_picture = true;
            for (size_t k = 0; k < sizeof(picture) - 1 && is_picture; k++) {
                char ch = c[k];
                if (ch >= 'a' && ch <= 'z')
                    ch = (char)(ch - 'a' + 'A');
                is_picture = ch == picture[k];
            }
            if (is_picture) {
                put_le32(out, len);
                madrip_bytes_put(out, c, len);
                pb.count++;
            }
        }
        at += 4 + len;
    }
    if (!each_comment(tags, add_to_packet, &pb) || out->failed)
        return false;
    put32(out->data + count_at, pb.count);
    static const unsigned char zeros[512] = {0};
    while (out->len < size && !out->failed)
        madrip_bytes_put(out, zeros,
                         size - out->len < sizeof(zeros) ? size - out->len
                                                         : sizeof(zeros));
    return !out->failed;
}

/* Pages for a packet of @size bytes from @data, numbered from @seq. */
static void paginate(const unsigned char *data, size_t size, uint32_t serial,
                     uint32_t seq, madrip_bytes *out, uint32_t *pages)
{
    size_t segments = size / 255 + 1, done = 0;
    bool first = true;
    *pages = 0;
    while (segments) {
        size_t here = segments > 255 ? 255 : segments;
        size_t body = 0;
        unsigned char header[27 + 255];
        memcpy(header, "OggS", 4);
        header[4] = 0;
        header[5] = first ? 0 : 1; /* continued */
        bool last = here == segments;
        /* The granule: 0 where the packet ends, else none (-1). */
        memset(header + 6, last ? 0x00 : 0xFF, 8);
        put32(header + 14, serial);
        put32(header + 18, seq + *pages);
        put32(header + 22, 0);
        header[26] = (unsigned char)here;
        for (size_t i = 0; i < here; i++) {
            size_t left = size - done - body;
            unsigned char lace = left >= 255 ? 255 : (unsigned char)left;
            if (last && i == here - 1)
                lace = (unsigned char)(size - done - body);
            header[27 + i] = lace;
            body += lace;
        }
        size_t page_at = out->len;
        madrip_bytes_put(out, header, 27 + here);
        madrip_bytes_put(out, data + done, body);
        if (!out->failed)
            set_crc(out->data + page_at, 27 + here + body);
        done += body;
        segments -= here;
        first = false;
        (*pages)++;
    }
}

static madrip_status read_file(const char *path, unsigned char **data,
                               size_t *size, madrip_error *err)
{
    FILE *f = madrip_fopen(path, "rb");
    if (!f)
        return madrip_fail_file(err, MADRIP_ERR_OPEN, MADRIP_E_FILE_OPEN,
                                N_("%s: cannot open"), path);
    madrip_bytes b = {0};
    unsigned char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
        madrip_bytes_put(&b, buf, n);
    bool bad = ferror(f) != 0;
    fclose(f);
    if (bad || b.failed) {
        free(b.data);
        return (bad ? madrip_fail(err, MADRIP_ERR_READ, MADRIP_E_FILE_READ,
                                  N_("%s: cannot read"), path)
                    : madrip_fail_memory(err));
    }
    *data = b.data;
    *size = b.len;
    return MADRIP_OK;
}

static madrip_status opus_update_tags(const void *settings, const char *path,
                                      const madrip_tags *tags,
                                      const madrip_picture *picture,
                                      madrip_error *err)
{
    (void)picture; /* the file's own are kept, as written */
    const opus_settings *cfg = settings;
    unsigned char *d = NULL;
    size_t n = 0;
    madrip_status st = read_file(path, &d, &n, err);
    if (st != MADRIP_OK)
        return st;

    /* The identification header's page, then the comment header's. */
    ogg_page first, pages[64];
    size_t count = 0, packet_size = 0;
    bool ok = read_page(d, n, 0, &first) && first.ends_packet;
    size_t at = ok ? first.header_size + first.body_size : 0;
    while (ok) {
        ok = count < sizeof(pages) / sizeof(pages[0]) &&
             read_page(d, n, at, &pages[count]);
        if (!ok)
            break;
        packet_size += pages[count].body_size;
        at += pages[count].header_size + pages[count].body_size;
        if (pages[count++].ends_packet)
            break;
    }
    unsigned char *old = ok ? malloc(packet_size ? packet_size : 1) : NULL;
    if (!ok || !old) {
        free(d);
        free(old);
        return (ok ? madrip_fail_memory(err)
                   : madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_FILE_FORMAT,
                                 N_("%s: not a %s file madrip can read"), path,
                                 "Ogg Opus"));
    }
    size_t o = 0;
    for (size_t i = 0; i < count; i++) {
        memcpy(old + o, d + pages[i].at + pages[i].header_size,
               pages[i].body_size);
        o += pages[i].body_size;
    }

    /* As it fits: the same size, in place. */
    madrip_bytes packet = {0};
    if (!build_comments(old, packet_size, tags, packet_size, &packet)) {
        free(d);
        free(old);
        free(packet.data);
        return madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_FILE_DAMAGED,
                           N_("%s: cut short or damaged"), path);
    }
    if (packet.len == packet_size) {
        FILE *f = madrip_fopen(path, "r+b");
        st = f ? MADRIP_OK
               : madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_OPEN,
                                  N_("%s: cannot open"), path);
        o = 0;
        for (size_t i = 0; i < count && st == MADRIP_OK; i++) {
            unsigned char *page = d + pages[i].at;
            size_t size = pages[i].header_size + pages[i].body_size;
            memcpy(page + pages[i].header_size, packet.data + o,
                   pages[i].body_size);
            o += pages[i].body_size;
            set_crc(page, size);
            if (madrip_fseek64(f, (int64_t)pages[i].at, SEEK_SET) != 0 ||
                fwrite(page, 1, size, f) != size)
                st =
                    madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                                     N_("%s: cannot write"), path);
        }
        if (f && fclose(f) != 0 && st == MADRIP_OK)
            st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                                  N_("%s: cannot write"), path);
        free(d);
        free(old);
        free(packet.data);
        return st;
    }

    /* It does not: the header with fresh room on new pages, and every page
     * after numbered on from them. */
    free(packet.data);
    packet = (madrip_bytes){0};
    if (!build_comments(old, packet_size, tags, 0, &packet)) {
        free(d);
        free(old);
        return madrip_fail_memory(err);
    }
    size_t room = packet.len + (size_t)cfg->padding;
    free(packet.data);
    packet = (madrip_bytes){0};
    build_comments(old, packet_size, tags, room, &packet);
    free(old);

    madrip_bytes file = {0};
    madrip_bytes_put(&file, d, first.header_size + first.body_size);
    uint32_t serial = get32(d + 14), made = 0;
    paginate(packet.data, packet.len, serial, 1, &file, &made);
    free(packet.data);
    uint32_t shift = made - (uint32_t)count;
    for (ogg_page p; !file.failed && at < n && read_page(d, n, at, &p);
         at += p.header_size + p.body_size) {
        size_t page_at = file.len;
        madrip_bytes_put(&file, d + at, p.header_size + p.body_size);
        if (file.failed)
            break;
        unsigned char *q = file.data + page_at;
        put32(q + 18, get32(q + 18) + shift);
        set_crc(q, p.header_size + p.body_size);
    }
    bool whole = at == n;
    free(d);
    if (file.failed || !whole) {
        free(file.data);
        return (file.failed
                    ? madrip_fail_memory(err)
                    : madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_FILE_DAMAGED,
                                  N_("%s: cut short or damaged"), path));
    }

    size_t pl = strlen(path);
    char *tmp = malloc(pl + 5);
    if (!tmp) {
        free(file.data);
        return madrip_fail_memory(err);
    }
    memcpy(tmp, path, pl);
    memcpy(tmp + pl, ".tmp", 5);
    FILE *f = madrip_fopen(tmp, "wb");
    if (!f)
        st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_CREATE,
                              N_("%s: cannot create"), tmp);
    else if (fwrite(file.data, 1, file.len, f) != file.len)
        st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                              N_("%s: cannot write"), tmp);
    if (f && fclose(f) != 0 && st == MADRIP_OK)
        st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                              N_("%s: cannot write"), tmp);
    if (st == MADRIP_OK && madrip_rename(tmp, path) != 0)
        st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_REPLACE,
                              N_("%s: cannot replace it"), path);
    if (st != MADRIP_OK)
        madrip_remove(tmp);
    free(tmp);
    free(file.data);
    return st;
}

const madrip_encoder madrip_encoder_opus = {
    .info = {MADRIP_INFO_OPUS, .available = true},
    .settings_size = sizeof(opus_settings),
    .init = opus_init,
    .set_option = opus_set_option,
    .stream_size = sizeof(opus_stream),
    .open = opus_open,
    .write = opus_write,
    .finish = opus_finish,
    .close = opus_close,
    .update_tags = opus_update_tags,
};
