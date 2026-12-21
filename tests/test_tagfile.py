#!/usr/bin/env python3
# This file is part of madrip.
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tags written by container (app/src/tagfile.c) into real encoders'
files: each encoder installed of flac, lame, fdkaac, oggenc, opusenc,
wavpack and mac.  The audio as it was, the tags as FFmpeg reads them,
the cover, and the encoder's own (MP4's gapless playback) kept.

    test_tagfile.py TEST_TAGFILE DISC.BIN WORKDIR
"""

import os
import shutil
import struct
import subprocess
import sys
import zlib

SECTOR = 2352
# The system's programs with their own libraries, not the build's, and
# FFmpeg's own settings, not the user's.
TOOL_ENV = {k: v for k, v in os.environ.items()
            if k not in ('LD_LIBRARY_PATH', 'DYLD_LIBRARY_PATH')
            and not k.startswith('AV_')}


def png(width, height):
    def chunk(kind, data):
        return (struct.pack('>I', len(data)) + kind + data +
                struct.pack('>I', zlib.crc32(kind + data) & 0xffffffff))
    rows = b''.join(b'\0' + b''.join(bytes((x * 40 % 256, y * 60 % 256, 128))
                                      for x in range(width))
                    for y in range(height))
    return (b'\x89PNG\r\n\x1a\n' +
            chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2, 0,
                                       0, 0)) +
            chunk(b'IDAT', zlib.compress(rows)) + chunk(b'IEND', b''))


# kind, extension, the encoder's command (IN a WAV, OUT its file), and
# whether a cover madrip gives is written.
ENCODERS = [
    ('flac', 'flac', ['flac', '--silent', '-o', 'OUT', 'IN'], True),
    ('id3v2', 'mp3', ['lame', '--quiet', 'IN', 'OUT'], True),
    ('mp4', 'm4a', ['fdkaac', '--silent', '-m', '4', '-o', 'OUT', 'IN'],
     True),
    ('ogg', 'ogg', ['oggenc', '-Q', '-o', 'OUT', 'IN'], True),
    ('ogg', 'opus', ['opusenc', '--quiet', 'IN', 'OUT'], True),
    ('apev2', 'wv', ['wavpack', '-q', '-y', 'IN', '-o', 'OUT'], True),
    ('apev2', 'ape', ['mac', 'IN', 'OUT', '-c2000'], True),
]


def main():
    tool, bin_path, work = sys.argv[1:4]
    ffmpeg, ffprobe = shutil.which('ffmpeg'), shutil.which('ffprobe')
    if not ffmpeg or not ffprobe:
        print('no ffmpeg: skipped')
        sys.exit(77)
    present = [e for e in ENCODERS if shutil.which(e[2][0])]
    if not present:
        print('none of the encoders: skipped')
        sys.exit(77)
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    with open(bin_path, 'rb') as f:
        pcm = f.read()[:450 * SECTOR]  # track 1
    wav = os.path.join(work, 'track.wav')
    with open(wav, 'wb') as f:
        f.write(b'RIFF' + struct.pack('<I', 36 + len(pcm)) + b'WAVE' +
                b'fmt ' + struct.pack('<IHHIIHH', 16, 1, 2, 44100,
                                      44100 * 4, 4, 16) +
                b'data' + struct.pack('<I', len(pcm)) + pcm)
    cover = os.path.join(work, 'cover.png')
    with open(cover, 'wb') as f:
        f.write(png(16, 8))

    def run_tool(kind, path, tags, picture='-', expect=0):
        # The tags in a UTF-8 file: Windows' command line is not UTF-8.
        text = os.path.join(work, 'tags.txt')
        with open(text, 'w', encoding='utf-8', newline='\n') as f:
            f.write(''.join(t + '\n' for t in tags))
        p = subprocess.run([tool, '--tag', kind, path, text, picture],
                           capture_output=True)
        assert p.returncode == expect, (path, p.returncode, p.stderr)

    def decoded(path):
        p = subprocess.run([ffmpeg, '-v', 'error', '-i', path, '-map', '0:a',
                            '-f', 's16le', '-'], capture_output=True,
                           check=True, env=TOOL_ENV)
        return p.stdout

    def probe(path):
        """The tags, the format's and the audio stream's, lower-cased
        keys; and how many pictures."""
        out = subprocess.run(
            [ffprobe, '-v', 'error', '-show_entries',
             'format_tags:stream=codec_type:stream_tags:'
             'stream_disposition=attached_pic', '-of', 'flat', path],
            capture_output=True, check=True, env=TOOL_ENV).stdout.decode()
        tags, pictures, video = {}, 0, set()
        lines = [line.partition('=') for line in out.splitlines()]
        for key, _, value in lines:
            if key.endswith('.codec_type') and value == '"video"':
                video.add(key.rsplit('.', 1)[0])
        for key, _, value in lines:
            value = value.strip('"')
            where, _, name = key.partition('.tags.')
            if name and where not in video:  # not the cover's own
                tags.setdefault(name.lower(), value)
            if key.endswith('disposition.attached_pic') and value == '1':
                pictures += 1
        return tags, pictures

    every = ['TITLE=Café', 'ARTIST=The Testers', 'ALBUM=Noise',
             'TRACKNUMBER=3', 'TRACKTOTAL=12', 'DATE=2026',
             'MUSICBRAINZ_ALBUMID=0f6b3d9e-1d2c-4e0b-9a6e-0123456789ab']
    for kind, ext, command, takes_cover in present:
        path = os.path.join(work, 'track.' + ext)
        p = subprocess.run([path if a == 'OUT' else wav if a == 'IN' else a
                            for a in command], capture_output=True,
                           env=TOOL_ENV)
        if p.returncode != 0 or not os.path.exists(path):
            # mac, say, of a version that takes other arguments
            print('%s did not encode: %s' % (command[0], p.stderr[-200:]))
            continue
        audio = decoded(path)
        before, _ = probe(path)

        run_tool(kind, path, every, cover)
        assert decoded(path) == audio, ext
        tags, pictures = probe(path)
        assert tags.get('title') == 'Café', (ext, tags)
        assert tags.get('artist') == 'The Testers', (ext, tags)
        assert tags.get('album') == 'Noise', (ext, tags)
        assert tags.get('track', '').split('/')[0] == '3', (ext, tags)
        assert pictures == (1 if takes_cover else 0), (ext, pictures)
        if ext == 'm4a':
            # fdkaac's gapless playback and its name kept.
            assert tags.get('itunsmpb') == before.get('itunsmpb'), tags
            assert before.get('itunsmpb'), before
            assert tags.get('encoder') == before.get('encoder'), tags
        # Given again: one cover still.
        run_tool(kind, path, every, cover)
        assert probe(path)[1] == (1 if takes_cover else 0), ext

        # Fewer: the others gone, the audio as it was.  Ogg's, APEv2's and
        # FLAC's cover kept with none given; MP4's and ID3v2's not.
        run_tool(kind, path, ['TITLE=Short'])
        assert decoded(path) == audio, ext
        tags, pictures = probe(path)
        assert tags.get('title') == 'Short', (ext, tags)
        assert 'artist' not in tags and 'album' not in tags, (ext, tags)
        keeps = kind in ('ogg', 'apev2', 'flac')
        assert pictures == (1 if takes_cover and keeps else 0), \
            (ext, pictures)
        # The same again: the same file.
        with open(path, 'rb') as f:
            once = f.read()
        run_tool(kind, path, ['TITLE=Short'])
        with open(path, 'rb') as f:
            assert f.read() == once, ext
        print('%s (%s): ok' % (ext, command[0]))

    # Not the container it is said to be: refused, left alone.
    with open(wav, 'rb') as f:
        was = f.read()
    for kind in ('ogg', 'mp4', 'flac'):
        p = subprocess.run([tool, '--tag', kind, wav,
                            os.path.join(work, 'tags.txt')],
                           capture_output=True)
        assert p.returncode != 0, (kind, p.stderr)
        with open(wav, 'rb') as f:
            assert f.read() == was, kind
    shutil.rmtree(work)


if __name__ == '__main__':
    main()
