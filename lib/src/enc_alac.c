/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ALAC (Apple Lossless) in .m4a, with macOS's own AudioToolbox: Apple's
 * encoder and decoder, writing and reading through madrip's FILE by
 * AudioFile's callbacks.  The tags are madrip's (mp4tags.c), written into
 * moov once AudioToolbox has finished the file.
 */

#include <stdlib.h>
#include <string.h>

#include <AudioToolbox/AudioToolbox.h>

#include "alac.h"
#include "encoder.h"
#include "mp4tags.h"

/* An OSStatus as Apple writes them: four characters where they are
 * printable, else the number. */
static void os_status_text(OSStatus s, char out[16])
{
    uint32_t v = (uint32_t)s;
    unsigned char c[4] = {(unsigned char)(v >> 24), (unsigned char)(v >> 16),
                          (unsigned char)(v >> 8), (unsigned char)v};
    bool printable = true;
    for (int i = 0; i < 4; i++)
        printable = printable && c[i] >= 32 && c[i] < 127;
    if (printable)
        snprintf(out, 16, "'%c%c%c%c'", c[0], c[1], c[2], c[3]);
    else
        snprintf(out, 16, "%d", (int)s);
}

static madrip_status os_error(madrip_error *err, madrip_status st,
                              const char *what, OSStatus s)
{
    char code[16];
    os_status_text(s, code);
    return madrip_set_error(err, st, "alac: %s (AudioToolbox: %s)", what, code);
}

/* --------------------------------------------------------------------- */
/* AudioFile on a FILE                                                   */

static OSStatus file_read(void *opaque, SInt64 at, UInt32 want, void *buffer,
                          UInt32 *got)
{
    FILE *f = opaque;
    *got = 0;
    if (madrip_fseek64(f, at, SEEK_SET) != 0)
        return kAudioFilePositionError;
    size_t n = fread(buffer, 1, want, f);
    *got = (UInt32)n;
    if (n == 0 && want > 0)
        return ferror(f) ? kAudioFileUnspecifiedError
                         : kAudioFileEndOfFileError;
    return noErr;
}

static OSStatus file_write(void *opaque, SInt64 at, UInt32 count,
                           const void *buffer, UInt32 *written)
{
    FILE *f = opaque;
    *written = 0;
    if (madrip_fseek64(f, at, SEEK_SET) != 0)
        return kAudioFilePositionError;
    size_t n = fwrite(buffer, 1, count, f);
    *written = (UInt32)n;
    return n == count ? noErr : kAudioFileUnspecifiedError;
}

static SInt64 file_size(void *opaque)
{
    FILE *f = opaque;
    if (fflush(f) != 0 || madrip_fseek64(f, 0, SEEK_END) != 0)
        return 0;
    int64_t n = madrip_ftell64(f);
    return n < 0 ? 0 : n;
}

static OSStatus file_set_size(void *opaque, SInt64 size)
{
    return madrip_ftruncate64(opaque, size) == 0 ? noErr
                                                 : kAudioFileUnspecifiedError;
}

/* CD audio as madrip has it: 16-bit stereo at 44.1 kHz, this machine's
 * byte order. */
static AudioStreamBasicDescription pcm_format(void)
{
    AudioStreamBasicDescription d;
    memset(&d, 0, sizeof(d));
    d.mSampleRate = MADRIP_SAMPLE_RATE;
    d.mFormatID = kAudioFormatLinearPCM;
    d.mFormatFlags = kAudioFormatFlagIsSignedInteger |
                     kAudioFormatFlagIsPacked | kAudioFormatFlagsNativeEndian;
    d.mBytesPerPacket = 4;
    d.mFramesPerPacket = 1;
    d.mBytesPerFrame = 4;
    d.mChannelsPerFrame = MADRIP_CHANNELS;
    d.mBitsPerChannel = MADRIP_BITS_PER_SAMPLE;
    return d;
}

/* --------------------------------------------------------------------- */
/* Writing                                                               */

typedef struct alac_stream {
    FILE *file;
    AudioFileID audio;
    ExtAudioFileRef ext;
    madrip_tags *tags;
    unsigned char *cover;
    madrip_picture picture;
} alac_stream;

static madrip_status alac_open(void *stream, const void *settings, FILE *file,
                               const madrip_tags *tags,
                               const madrip_picture *picture, uint64_t frames,
                               madrip_error *err)
{
    (void)settings;
    (void)frames;
    alac_stream *s = stream;
    s->file = file;
    /* AudioToolbox writes moov after the audio, going back to it: a pipe
     * cannot be gone back in. */
    if (madrip_ftell64(file) < 0 || madrip_fseek64(file, 0, SEEK_SET) != 0)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "alac: an M4A file cannot be written to "
                                "standard output");
    if (!(s->tags = tags ? madrip_tags_copy(tags) : madrip_tags_new()))
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    if (picture && picture->size) {
        if (!(s->cover = malloc(picture->size)))
            return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
        memcpy(s->cover, picture->data, picture->size);
        s->picture = *picture;
        s->picture.data = s->cover;
    }

    AudioStreamBasicDescription alac;
    memset(&alac, 0, sizeof(alac));
    alac.mSampleRate = MADRIP_SAMPLE_RATE;
    alac.mFormatID = kAudioFormatAppleLossless;
    alac.mFormatFlags = kAppleLosslessFormatFlag_16BitSourceData;
    alac.mFramesPerPacket = 4096;
    alac.mChannelsPerFrame = MADRIP_CHANNELS;
    OSStatus os = AudioFileInitializeWithCallbacks(
        file, file_read, file_write, file_size, file_set_size,
        kAudioFileM4AType, &alac, 0, &s->audio);
    if (os != noErr) {
        s->audio = NULL;
        return os_error(err, MADRIP_ERR_WRITE, "cannot start an M4A file", os);
    }
    if ((os = ExtAudioFileWrapAudioFileID(s->audio, true, &s->ext)) != noErr) {
        s->ext = NULL;
        return os_error(err, MADRIP_ERR_WRITE, "cannot start the encoder", os);
    }
    AudioStreamBasicDescription pcm = pcm_format();
    if ((os = ExtAudioFileSetProperty(s->ext,
                                      kExtAudioFileProperty_ClientDataFormat,
                                      sizeof(pcm), &pcm)) != noErr)
        return os_error(err, MADRIP_ERR_WRITE, "the encoder refused CD audio",
                        os);
    return MADRIP_OK;
}

static madrip_status alac_write(void *stream, const int16_t *samples,
                                size_t frames, madrip_error *err)
{
    alac_stream *s = stream;
    while (frames) {
        UInt32 n = frames > 65536 ? 65536 : (UInt32)frames;
        AudioBufferList list;
        list.mNumberBuffers = 1;
        list.mBuffers[0].mNumberChannels = MADRIP_CHANNELS;
        list.mBuffers[0].mDataByteSize = n * 4;
        /* AudioToolbox does not change what it is given to write. */
        list.mBuffers[0].mData = (void *)(uintptr_t)samples;
        OSStatus os = ExtAudioFileWrite(s->ext, n, &list);
        if (os != noErr)
            return os_error(err, MADRIP_ERR_WRITE, "cannot encode", os);
        samples += (size_t)n * MADRIP_CHANNELS;
        frames -= n;
    }
    return MADRIP_OK;
}

static madrip_status alac_finish(void *stream, madrip_error *err)
{
    alac_stream *s = stream;
    OSStatus os = ExtAudioFileDispose(s->ext);
    s->ext = NULL;
    if (os != noErr)
        return os_error(err, MADRIP_ERR_WRITE, "cannot finish encoding", os);
    os = AudioFileClose(s->audio);
    s->audio = NULL;
    if (os != noErr)
        return os_error(err, MADRIP_ERR_WRITE, "cannot finish the M4A file",
                        os);
    return madrip_mp4_write_tags(s->file, "alac", s->tags,
                                 s->cover ? &s->picture : NULL, err);
}

static void alac_close(void *stream)
{
    alac_stream *s = stream;
    if (s->ext)
        ExtAudioFileDispose(s->ext);
    if (s->audio)
        AudioFileClose(s->audio);
    madrip_tags_free(s->tags);
    free(s->cover);
}

static madrip_status alac_update_tags(const void *settings, const char *path,
                                      const madrip_tags *tags,
                                      const madrip_picture *picture,
                                      madrip_error *err)
{
    (void)settings;
    FILE *f = madrip_fopen(path, "r+b");
    if (!f)
        return madrip_file_error(err, MADRIP_ERR_WRITE, path, "cannot open");
    madrip_status st = madrip_mp4_write_tags(f, path, tags, picture, err);
    if (fclose(f) != 0 && st == MADRIP_OK)
        st = madrip_set_error(err, MADRIP_ERR_WRITE, "%s: cannot write", path);
    return st;
}

const madrip_encoder madrip_encoder_alac = {
    .info = {MADRIP_INFO_ALAC, .available = true},
    .stream_size = sizeof(alac_stream),
    .open = alac_open,
    .write = alac_write,
    .finish = alac_finish,
    .close = alac_close,
    .update_tags = alac_update_tags,
};

/* --------------------------------------------------------------------- */
/* Reading                                                               */

typedef struct reader {
    FILE *file;
    AudioFileID audio;
    ExtAudioFileRef ext;
} reader;

static void reader_close(reader *r)
{
    if (r->ext)
        ExtAudioFileDispose(r->ext);
    if (r->audio)
        AudioFileClose(r->audio);
    if (r->file)
        fclose(r->file);
}

/* @path opened, checked to be ALAC of CD audio, ready to be read as
 * 16-bit stereo; *@frames its length. */
static madrip_status reader_open(reader *r, const char *path, uint64_t *frames,
                                 madrip_error *err)
{
    memset(r, 0, sizeof(*r));
    if (!(r->file = madrip_fopen(path, "rb")))
        return madrip_file_error(err, MADRIP_ERR_OPEN, path, "cannot open");
    OSStatus os =
        AudioFileOpenWithCallbacks(r->file, file_read, NULL, file_size, NULL,
                                   kAudioFileM4AType, &r->audio);
    if (os != noErr) {
        r->audio = NULL;
        return madrip_set_error(err, MADRIP_ERR_PARSE,
                                "%s: not an M4A file macOS can read", path);
    }
    if ((os = ExtAudioFileWrapAudioFileID(r->audio, false, &r->ext)) != noErr) {
        r->ext = NULL;
        return os_error(err, MADRIP_ERR_PARSE, "cannot open a decoder", os);
    }
    AudioStreamBasicDescription d;
    UInt32 size = sizeof(d);
    if ((os = ExtAudioFileGetProperty(
             r->ext, kExtAudioFileProperty_FileDataFormat, &size, &d)) != noErr)
        return os_error(err, MADRIP_ERR_PARSE, "cannot tell the format", os);
    if (d.mFormatID != kAudioFormatAppleLossless)
        return madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                                "%s: not ALAC (a lossy file's audio is not "
                                "the disc's, and cannot be verified)",
                                path);
    if (d.mChannelsPerFrame != 2 || d.mSampleRate < MADRIP_SAMPLE_RATE - 0.5 ||
        d.mSampleRate > MADRIP_SAMPLE_RATE + 0.5 ||
        d.mFormatFlags != kAppleLosslessFormatFlag_16BitSourceData)
        return madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                                "%s: not CD audio (16-bit stereo at "
                                "44100 Hz)",
                                path);
    SInt64 length = 0;
    size = sizeof(length);
    if ((os = ExtAudioFileGetProperty(r->ext,
                                      kExtAudioFileProperty_FileLengthFrames,
                                      &size, &length)) != noErr ||
        length < 0)
        return os_error(err, MADRIP_ERR_PARSE, "cannot tell its length", os);
    AudioStreamBasicDescription pcm = pcm_format();
    if ((os = ExtAudioFileSetProperty(r->ext,
                                      kExtAudioFileProperty_ClientDataFormat,
                                      sizeof(pcm), &pcm)) != noErr)
        return os_error(err, MADRIP_ERR_PARSE, "the decoder refused CD audio",
                        os);
    *frames = (uint64_t)length;
    return MADRIP_OK;
}

madrip_status madrip_alac_probe(const char *path, uint64_t *frames,
                                madrip_error *err)
{
    reader r;
    madrip_status st = reader_open(&r, path, frames, err);
    reader_close(&r);
    return st;
}

madrip_status madrip_alac_read(const char *path,
                               int (*sink)(void *, const int16_t *, size_t),
                               void *opaque, madrip_error *err)
{
    reader r;
    uint64_t frames = 0, got = 0;
    madrip_status st = reader_open(&r, path, &frames, err);
    enum { CHUNK = 4096 };
    int16_t *buf = st == MADRIP_OK ? malloc(CHUNK * 4) : NULL;
    if (st == MADRIP_OK && !buf)
        st = madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    while (st == MADRIP_OK) {
        AudioBufferList list;
        list.mNumberBuffers = 1;
        list.mBuffers[0].mNumberChannels = MADRIP_CHANNELS;
        list.mBuffers[0].mDataByteSize = CHUNK * 4;
        list.mBuffers[0].mData = buf;
        UInt32 n = CHUNK;
        OSStatus os = ExtAudioFileRead(r.ext, &n, &list);
        if (os != noErr) {
            st = os_error(err, MADRIP_ERR_PARSE, "cannot decode", os);
            break;
        }
        if (n == 0)
            break;
        got += n;
        if (sink(opaque, buf, n) != 0)
            st = madrip_set_error(err, MADRIP_ERR_CANCELLED, "stopped");
    }
    if (st == MADRIP_OK && got != frames)
        st = madrip_set_error(err, MADRIP_ERR_PARSE,
                              "%s: cut short, or damaged", path);
    free(buf);
    reader_close(&r);
    return st;
}
