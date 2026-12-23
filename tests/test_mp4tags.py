#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""lib/src/mp4tags.c, ALAC's tags, on FFmpeg's ALAC files: moov after the
audio, as FFmpeg writes it, and before (+faststart), the tags replaced
again and again, the audio never touched.

    test_mp4tags.py MP4TAG_TOOL DISC.bin WORKDIR
"""

import os
import shutil
import struct
import subprocess
import sys
import zlib

SECTOR = 2352
# Reference tools run without the test's library paths.
TOOL_ENV = {k: v for k, v in os.environ.items()
            if k not in ('LD_LIBRARY_PATH', 'DYLD_LIBRARY_PATH')}


def png(width, height, noise=False):
    """A PNG image: flat, or of noise, which does not compress."""
    def chunk(kind, data):
        body = kind + data
        return struct.pack('>I', len(data)) + body + \
            struct.pack('>I', zlib.crc32(body))
    rows = b''.join(b'\0' + (os.urandom(3 * width) if noise
                              else b'\x80\x40\x20' * width)
                    for _ in range(height))
    return (b'\x89PNG\r\n\x1a\n' +
            chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0,
                                       0)) +
            chunk(b'IDAT', zlib.compress(rows)) + chunk(b'IEND', b''))


def atoms(data, start=0, end=None):
    """The top-level atoms: (type, offset, size)."""
    end = len(data) if end is None else end
    out = []
    p = start
    while p + 8 <= end:
        size, kind = struct.unpack('>I4s', data[p:p + 8])
        if size == 1:
            size = struct.unpack('>Q', data[p + 8:p + 16])[0]
        elif size == 0:
            size = end - p
        out.append((kind.decode('latin-1'), p, size))
        p += size
    assert p == end, (p, end)
    return out


def add_encoder_items(path):
    """Give @path's ilst, at the end of the file, what an encoder such as
    fdkaac writes there for players: a freeform iTunSMPB (gapless
    playback's delay and padding) and the encoder's name, \xa9too."""
    with open(path, 'rb') as f:
        data = bytearray(f.read())

    def item(kind, body):
        return struct.pack('>I4s', 8 + len(body), kind) + body

    def text(value):
        return item(b'data', struct.pack('>II', 1, 0) + value)

    # No delay or padding, the 264600 frames of the ALAC.  (FFmpeg trims
    # AAC by it, not ALAC: test_tagfile.py's fdkaac file shows that.)
    smpb = b' 00000000 00000000 00000000 0000000000040998'
    extra = (item(b'----', item(b'mean', b'\0' * 4 + b'com.apple.iTunes') +
                  item(b'name', b'\0' * 4 + b'iTunSMPB') + text(smpb)) +
             item(b'\xa9too', text(b'an encoder')))
    # moov/udta/meta/ilst, each grown by extra; ilst last in meta, meta
    # in udta and udta in moov, as mp4tags.c writes them.
    chain = []
    start, end = 0, len(data)
    for kind, skip in (('moov', 0), ('udta', 0), ('meta', 4), ('ilst', 0)):
        found = [a for a in atoms(data, start, end) if a[0] == kind]
        assert found, kind
        _, at, size = found[-1]
        assert at + size == end, kind  # last, so nothing moves
        chain.append(at)
        start, end = at + 8 + skip, at + size
    for at in chain:
        size = struct.unpack('>I', data[at:at + 4])[0]
        data[at:at + 4] = struct.pack('>I', size + len(extra))
    data[end:end] = extra
    with open(path, 'wb') as f:
        f.write(data)
    return smpb.decode()


def main():
    tool, bin_path, work = sys.argv[1:4]
    ffmpeg, ffprobe = shutil.which('ffmpeg'), shutil.which('ffprobe')
    if not ffmpeg or not ffprobe:
        print('no ffmpeg: skipped')
        sys.exit(77)
    try:
        import mutagen.mp4
    except ImportError:
        mutagen = None
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    with open(bin_path, 'rb') as f:
        pcm = f.read()[:450 * SECTOR]  # track 1
    raw = os.path.join(work, 'track.pcm')
    with open(raw, 'wb') as f:
        f.write(pcm)
    cover = os.path.join(work, 'cover.png')
    with open(cover, 'wb') as f:
        f.write(png(16, 8))
    big_cover = os.path.join(work, 'big.png')
    with open(big_cover, 'wb') as f:
        f.write(png(400, 250, noise=True))  # past what any moov has room for

    def run_tool(path, *args, expect=0):
        # The tags in a UTF-8 file: Windows' command line is not UTF-8.
        tags = os.path.join(work, 'tags.txt')
        with open(tags, 'w', encoding='utf-8', newline='\n') as f:
            f.write(''.join(a + '\n' for a in args if '=' in a))
        rest = [a for a in args if '=' not in a]
        p = subprocess.run([tool, path, '--tags', tags, *rest],
                           capture_output=True)
        assert p.returncode == expect, (p.returncode, p.stderr)
        return p

    def decoded(path):
        p = subprocess.run([ffmpeg, '-v', 'warning', '-i', path, '-map',
                            '0:a', '-f', 's16le', '-'], capture_output=True, check=True,
                           env=TOOL_ENV)
        # A cover is a picture stream to FFmpeg, which says so of its own
        # covers too.
        noise = [line for line in p.stderr.decode().splitlines()
                 if not line.endswith('timescale not set')
                 and 'Discarding format metadata' not in line]
        assert not noise, p.stderr
        return p.stdout

    def probe(path):
        out = subprocess.run([ffprobe, '-v', 'error', '-show_entries',
                              'format_tags', '-of', 'default=nw=1', path],
                             capture_output=True, check=True,
                             env=TOOL_ENV).stdout.decode()
        return {line[4:].split('=', 1)[0].lower(): line.split('=', 1)[1]
                for line in out.splitlines()}

    every = ['TITLE=Café', 'ARTIST=One', 'ARTIST=Two',
             'ALBUM=Noise', 'ALBUMARTIST=The Testers', 'DATE=2026-12-04',
             'TRACKNUMBER=3', 'TRACKTOTAL=12', 'DISCNUMBER=1',
             'DISCTOTAL=2', 'GENRE=Noise', 'COMPILATION=1', 'BPM=120',
             'MUSICBRAINZ_ALBUMID=0f6b3d9e-1d2c-4e0b-9a6e-0123456789ab',
             'MUSICBRAINZ_TRACKID=11111111-2222-3333-4444-555555555555',
             'REPLAYGAIN_TRACK_GAIN=-1.23 dB', 'BARCODE=0724384960650',
             'COMMENT=hello']

    for name, flags in (('end', []), ('start', ['-movflags', '+faststart'])):
        path = os.path.join(work, name + '.m4a')
        subprocess.run([ffmpeg, '-v', 'error', '-f', 's16le', '-ar', '44100',
                        '-ac', '2', '-i', raw, '-c:a', 'alac', *flags, path],
                       check=True, env=TOOL_ENV)
        with open(path, 'rb') as f:
            data = f.read()
        kinds = [a[0] for a in atoms(data)]
        assert (kinds.index('moov') > kinds.index('mdat')) == (name == 'end'), \
            kinds
        assert decoded(path) == pcm

        # Every kind of tag, and a cover.
        run_tool(path, '--cover', cover, *every)
        assert decoded(path) == pcm
        tags = probe(path)
        assert tags['title'] == 'Café', tags
        # Older FFmpeg gives the first value, newer joins them.
        assert tags['artist'] in ('One', 'One;Two'), tags
        assert tags['track'] == '3/12', tags
        assert tags['disc'] == '1/2', tags
        assert tags['album_artist'] == 'The Testers', tags
        assert tags['comment'] == 'hello', tags
        if mutagen:
            t = mutagen.mp4.MP4(path).tags
            assert t['\xa9nam'] == ['Café'], t
            assert t['\xa9ART'] == ['One', 'Two'], t
            assert t['\xa9alb'] == ['Noise'], t
            assert t['aART'] == ['The Testers'], t
            assert t['\xa9day'] == ['2026-12-04'], t
            assert t['trkn'] == [(3, 12)], t
            assert t['disk'] == [(1, 2)], t
            assert t['cpil'] is True, t
            assert t['tmpo'] == [120], t
            free = '----:com.apple.iTunes:'
            assert t[free + 'MusicBrainz Album Id'] == \
                [b'0f6b3d9e-1d2c-4e0b-9a6e-0123456789ab'], t
            assert t[free + 'MusicBrainz Track Id'] == \
                [b'11111111-2222-3333-4444-555555555555'], t
            assert t[free + 'replaygain_track_gain'] == [b'-1.23 dB'], t
            assert t[free + 'BARCODE'] == [b'0724384960650'], t
            assert len(t['covr']) == 1 and \
                t['covr'][0].imageformat == mutagen.mp4.MP4Cover.FORMAT_PNG
            with open(cover, 'rb') as f:
                assert bytes(t['covr'][0]) == f.read()

        # Copied to another file as they are (madrip repair's), the cover
        # too; and none copied from a file that has none.
        plain = os.path.join(work, name + '-plain.m4a')
        subprocess.run([ffmpeg, '-v', 'error', '-f', 's16le', '-ar', '44100',
                        '-ac', '2', '-i', raw, '-c:a', 'alac', *flags, plain],
                       check=True, env=TOOL_ENV)
        copy = os.path.join(work, name + '-copy.m4a')
        shutil.copyfile(plain, copy)
        p = subprocess.run([tool, copy, '--copy-from', path],
                           capture_output=True)
        assert p.returncode == 0, p.stderr
        assert decoded(copy) == pcm
        assert probe(copy) == probe(path)
        if mutagen:
            assert dict(mutagen.mp4.MP4(copy).tags) == \
                dict(mutagen.mp4.MP4(path).tags)
        p = subprocess.run([tool, copy, '--copy-from', plain],
                           capture_output=True)
        assert p.returncode == 0, p.stderr
        assert 'title' not in probe(copy), probe(copy)
        assert decoded(copy) == pcm

        # Fewer: the others gone, the file no larger.
        before = os.path.getsize(path)
        run_tool(path, 'TITLE=Short')
        assert os.path.getsize(path) <= before
        assert decoded(path) == pcm
        tags = probe(path)
        assert tags.get('title') == 'Short' and 'artist' not in tags, tags
        # The same again: the same file.
        with open(path, 'rb') as f:
            once = f.read()
        run_tool(path, 'TITLE=Short')
        with open(path, 'rb') as f:
            assert f.read() == once

        # Far more than moov had room for: before the audio, moved to the
        # end, a free atom where it was.
        run_tool(path, '--cover', big_cover, *every)
        assert decoded(path) == pcm
        with open(path, 'rb') as f:
            data = f.read()
        kinds = [a[0] for a in atoms(data)]
        assert kinds[-1] == 'moov' and kinds.count('moov') == 1, kinds
        if name == 'start':
            assert 'free' in kinds[:kinds.index('mdat')], kinds
        assert probe(path)['title'] == 'Café'
        # And smaller again, at the end now: cut to fit.
        run_tool(path, 'TITLE=Short')
        assert os.path.getsize(path) < len(data) - 300000
        assert decoded(path) == pcm
        assert probe(path)['title'] == 'Short'

    # Audio whose atom goes on to the file's end, whatever that is (its
    # size 0), and stray bytes after the last atom: tags with no room
    # where they were go after the audio, not into it.
    start = os.path.join(work, 'start-plain.m4a')
    with open(start, 'rb') as f:
        data = f.read()
    kinds = atoms(data)
    assert kinds[-1][0] == 'mdat', kinds
    at = kinds[-1][1]
    for name, changed in (('open', data[:at] + bytes(4) + data[at + 4:]),
                          ('stray', data + b'\0\0\0')):
        path = os.path.join(work, name + '.m4a')
        with open(path, 'wb') as f:
            f.write(changed)
        run_tool(path, '--cover', big_cover, *every)
        with open(path, 'rb') as f:
            kinds = [a[0] for a in atoms(f.read())]
        assert kinds[-1] == 'moov' and kinds.count('moov') == 1, kinds
        assert decoded(path) == pcm
        assert probe(path)['title'] == 'Café'

    # What the encoder wrote for players kept when the tags are rewritten:
    # gapless playback's iTunSMPB, and its name unless ENCODEDBY is given.
    path = os.path.join(work, 'encoder.m4a')
    subprocess.run([ffmpeg, '-v', 'error', '-f', 's16le', '-ar', '44100',
                    '-ac', '2', '-i', raw, '-c:a', 'alac', '-map_metadata',
                    '-1', '-fflags', '+bitexact', path],
                   check=True, env=TOOL_ENV)
    run_tool(path, 'TITLE=Before')
    smpb = add_encoder_items(path)
    trimmed = pcm
    tags = probe(path)
    assert tags['itunsmpb'] == smpb and tags['encoder'] == 'an encoder', tags
    for n in range(2):
        run_tool(path, 'TITLE=After')
        tags = probe(path)
        assert tags['title'] == 'After', tags
        assert tags['itunsmpb'] == smpb, tags
        assert tags['encoder'] == 'an encoder', tags
        assert decoded(path) == trimmed
    if mutagen:
        t = mutagen.mp4.MP4(path).tags
        assert t['----:com.apple.iTunes:iTunSMPB'] == [smpb.encode()], t
        assert t['\xa9too'] == ['an encoder'], t
    # With a cover, still the audio's: FFmpeg gives iTunSMPB to the stream
    # it read last, and the cover is one.
    run_tool(path, '--cover', cover, 'TITLE=After')
    assert probe(path)['itunsmpb'] == smpb
    assert decoded(path) == trimmed
    run_tool(path, 'TITLE=After', 'ENCODEDBY=madrip')
    tags = probe(path)
    assert tags['encoder'] == 'madrip' and tags['itunsmpb'] == smpb, tags
    if mutagen:
        assert mutagen.mp4.MP4(path).tags['\xa9too'] == ['madrip']

    # Not MP4: refused, left alone.
    with open(raw, 'rb') as f:
        before = f.read()
    run_tool(raw, 'TITLE=x', expect=3)
    with open(raw, 'rb') as f:
        assert f.read() == before
    shutil.rmtree(work)


if __name__ == '__main__':
    main()
