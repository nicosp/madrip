#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The madrip CLI against the test image:
test_cli.py MADRIP DISC.cue DISC.bin WORKDIR [FLAC [METAFLAC]]

FLAC and METAFLAC, the reference tools, are optional: given, they check
madrip's FLAC files independently of the libFLAC madrip links."""

import hashlib
import json
import os
import re
import shutil
import signal
import struct
import subprocess
import sys
import time

# Reference tools (flac, metaflac, ffmpeg) run without the test's library
# path: in a sanitizer build it points at instrumented libraries, which a
# tool linking the same ones (FFmpeg links libcdio) cannot load.
TOOL_ENV = {k: v for k, v in os.environ.items()
            if k not in ('LD_LIBRARY_PATH', 'DYLD_LIBRARY_PATH')}


def audio(directory):
    """The files of a directory, its cue sheet and log aside."""
    return sorted(f for f in os.listdir(directory)
                  if not f.endswith(('.cue', '.log')))


SECTOR = 2352
TRACKS = {1: (0, 450), 2: (450, 1050), 3: (1500, 700)}


def cue_layout(sheet):
    """(track, INDEX 00, INDEX 01) in sectors from the start of the disc,
    read from a multi-file cue sheet as players do: each FILE's times are
    within it, and the files follow each other."""
    directory = os.path.dirname(sheet)
    with open(sheet, encoding='utf-8') as f:
        lines = f.read().splitlines()
    base = None
    size = 0
    tracks = {}
    track = None
    for line in lines:
        words = line.split()
        if line.startswith('FILE '):
            name = line[line.index('"') + 1:line.rindex('"')]
            base = 0 if base is None else base + size
            size = os.path.getsize(os.path.join(directory, name)) // SECTOR
        elif words and words[0] == 'TRACK':
            track = int(words[1])
            tracks[track] = [None, None]
        elif words and words[0] == 'INDEX':
            m, s, f = (int(x) for x in words[2].split(':'))
            tracks[track][int(words[1])] = base + (m * 60 + s) * 75 + f
    return [(n, i0 if i0 is not None else i1, i1)
            for n, (i0, i1) in sorted(tracks.items())]


def run(madrip, *args, expect=0, env=None):
    p = subprocess.run([madrip, *args], capture_output=True, env=env)
    if p.returncode != expect:
        sys.exit(f'madrip {" ".join(args)}: exit {p.returncode}, wanted '
                 f'{expect}\n{p.stderr.decode(errors="replace")}')
    # Text ends its lines with CR LF on Windows; audio on stdout (-o -) is
    # bytes as they are.
    pcm = any(a == '-o' and b == '-' for a, b in zip(args, args[1:]))
    if not pcm:
        p.stdout = p.stdout.replace(b'\r\n', b'\n')
    p.stderr = p.stderr.replace(b'\r\n', b'\n')
    return p


def check_mp3(madrip, cue, work, track_bytes):
    out = os.path.join(work, 'mp3')
    run(madrip, 'rip', '-q', '-m', 'none', '--verify', 'none', '-n', 'track%tracknumber%', '-d', cue,
        '-f', 'mp3,wav', '-o', out, '-T', 'ARTIST=Someone')
    names = audio(os.path.join(out, 'mp3'))
    assert names == ['track01.mp3', 'track02.mp3', 'track03.mp3'], names
    path = os.path.join(out, 'mp3', 'track02.mp3')
    with open(path, 'rb') as f:
        assert f.read(4) == b'ID3\x04'
    ffmpeg = shutil.which('ffmpeg')
    if ffmpeg:
        # Gapless: decoded, it is exactly the track, no more, no less.
        pcm = subprocess.run([ffmpeg, '-v', 'error', '-i', path, '-f', 's16le',
                              '-'], capture_output=True, check=True, env=TOOL_ENV).stdout
        assert len(pcm) == len(track_bytes(2)), (len(pcm),
                                                 len(track_bytes(2)))
    try:
        import mutagen.id3
    except ImportError:
        return
    tags = mutagen.id3.ID3(path)
    assert tags.version[:2] == (2, 4), tags.version
    assert str(tags['TPE1']) == 'Someone', tags
    assert str(tags['TRCK']) == '2/3', tags
    assert str(tags['TXXX:BARCODE']) == '0724384960650', tags
    for key in ('REPLAYGAIN_TRACK_GAIN', 'REPLAYGAIN_ALBUM_GAIN'):
        assert re.fullmatch(r'-?\d+\.\d\d dB', str(tags['TXXX:' + key])), tags
    tags1 = mutagen.id3.ID3(os.path.join(out, 'mp3', 'track01.mp3'))
    assert str(tags1['TSRC']) == 'GBAYE2600001', tags1


def wavpack_blocks(data):
    """Each block of a WavPack file: (offset, its size, its samples)."""
    at = 0
    while data[at:at + 4] == b'wvpk':
        size = struct.unpack_from('<I', data, at + 4)[0] + 8
        yield at, size, struct.unpack_from('<I', data, at + 20)[0]
        at += size


def wavpack_md5_at(data):
    """Where the MD5 (ID_MD5_CHECKSUM, 0x26, of 8 words) is: in the block
    of metadata alone after the audio, as libwavpack writes it."""
    for at, size, samples in wavpack_blocks(data):
        if samples == 0:
            i = data.find(b'\x26\x08', at + 32, at + size)
            if i >= 0:
                return at, size, i + 2
    return None


def wavpack_md5(path):
    data = read_file(path)
    where = wavpack_md5_at(data)
    return data[where[2]:where[2] + 16].hex() if where else None


def set_wavpack_md5(path, digest):
    """The MD5 replaced, and the block's checksum (libwavpack's: over its
    16-bit words, from -1, times 3 plus each) made right again."""
    data = bytearray(read_file(path))
    at, size, i = wavpack_md5_at(data)
    data[i:i + 16] = digest
    assert data[at + size - 6:at + size - 4] == b'\x2f\x02'  # 4 bytes
    csum = 0xffffffff
    for (w,) in struct.iter_unpack('<H', data[at:at + size - 6]):
        csum = (csum * 3 + w) & 0xffffffff
    struct.pack_into('<I', data, at + size - 4, csum)
    with open(path, 'wb') as f:
        f.write(data)


def check_wavpack(madrip, cue, work, track_bytes):
    """WavPack: exactly the tracks, as FFmpeg and WavPack's own wvunpack
    decode them, wvunpack's checks passed; an APEv2 tag with Picard's
    names, ReplayGain's added once the album's was known; the level
    option taken; madrip verify reads the files back; and standard
    output, the length known before."""
    out = os.path.join(work, 'wavpack')
    run(madrip, 'rip', '-q', '-m', 'cdtext', '--verify', 'none', '-d', cue,
        '-f', 'wavpack', '-o', out, '-n', '%tracknumber%', '-T',
        'COMMENT=hello')
    path = os.path.join(out, '01.wv')
    data = read_file(path)
    assert data[:4] == b'wvpk', data[:16]
    assert b'APETAGEX' in data[-64:], data[-64:]
    sheet = [f for f in os.listdir(out) if f.endswith('.cue')]
    err = run(madrip, 'verify', '--verify', 'none',
              os.path.join(out, sheet[0])).stderr.decode()
    assert "NOT the log's" not in err and "as the log's" in err, err
    assert 'Log:' not in err, err
    # A log changed since: said, and not a good verify, though every
    # track is as the log says.
    changed = os.path.join(work, 'wavpack-log-changed')
    shutil.copytree(out, changed)
    log_name = sheet[0][:-4] + '.log'
    text = read_file(changed, log_name)
    assert b'Track 01' in text
    with open(os.path.join(changed, log_name), 'wb') as f:
        f.write(text.replace(b'Track 01', b'Track 1 ', 1))
    p = subprocess.run([madrip, '--no-config', 'verify', '--verify', 'none',
                        os.path.join(changed, sheet[0])], capture_output=True)
    assert p.returncode == 3 and b'Log:         changed since the rip' in \
        p.stderr, (p.returncode, p.stderr)

    ffmpeg = shutil.which('ffmpeg')
    if ffmpeg and sys.byteorder == 'little':
        pcm = subprocess.run([ffmpeg, '-v', 'error', '-i', path, '-f',
                              's16le', '-'], capture_output=True, check=True,
                             env=TOOL_ENV).stdout
        assert pcm == track_bytes(1), (len(pcm), len(track_bytes(1)))
    wvunpack = shutil.which('wvunpack')
    if wvunpack:
        p = subprocess.run([wvunpack, '-q', '-v', path], capture_output=True,
                           env=TOOL_ENV)
        assert p.returncode == 0, p.stderr
        info = subprocess.run([wvunpack, '-s', path], capture_output=True,
                              check=True, env=TOOL_ENV).stdout.decode()
        assert 'lossless' in info and 'high' in info, info
    try:
        import mutagen.wavpack
        tags = mutagen.wavpack.WavPack(path).tags
        assert str(tags['Title']) == 'First', tags
        assert str(tags['Track']) == '1/3', tags
        assert str(tags['Comment']) == 'hello', tags
        for key in ('REPLAYGAIN_TRACK_GAIN', 'REPLAYGAIN_ALBUM_GAIN'):
            assert re.fullmatch(r'-?\d+\.\d\d dB', str(tags[key])), tags
    except ImportError:
        pass

    # Damaged: a block's checksum catches it, as WavPack has them.
    broken = os.path.join(work, 'wavpack-broken')
    shutil.copytree(out, broken)
    bad = bytearray(read_file(os.path.join(broken, '02.wv')))
    bad[len(bad) // 2] ^= 0x10
    with open(os.path.join(broken, '02.wv'), 'wb') as f:
        f.write(bad)
    p = subprocess.run([madrip, '--no-config', 'verify', '--verify', 'none',
                        os.path.join(broken, sheet[0])], capture_output=True)
    assert p.returncode != 0 and b'damaged' in p.stderr, p.stderr

    # The audio's MD5, as wavpack -m and CUETools store it: of the samples'
    # little-endian bytes, a WAV file's. wvunpack shows it.
    want = hashlib.md5(track_bytes(1)).hexdigest()
    assert wavpack_md5(path) == want, (wavpack_md5(path), want)
    if wvunpack:
        info = subprocess.run([wvunpack, '-s', path], capture_output=True,
                              check=True, env=TOOL_ENV).stdout.decode()
        assert re.search(r'original md5: +' + want, info), info
        # -m: wvunpack's own check of it (a warning, its status still 0).
        p = subprocess.run([wvunpack, '-v', '-m', path], capture_output=True,
                           env=TOOL_ENV)
        log = p.stderr.decode(errors='replace')
        assert p.returncode == 0 and 'unpacked md5:  ' + want in log, log
        assert 'do not' not in log, log

    # An MD5 that is not the audio's, in a block whose checksum is right:
    # madrip verify says so, as wvunpack -m does.
    lying = os.path.join(work, 'wavpack-md5')
    shutil.copytree(out, lying)
    set_wavpack_md5(os.path.join(lying, '01.wv'), bytes(16))
    assert wavpack_md5(os.path.join(lying, '01.wv')) == '00' * 16
    p = subprocess.run([madrip, '--no-config', 'verify', '--verify', 'none',
                        os.path.join(lying, sheet[0])], capture_output=True)
    assert p.returncode != 0 and b'not what its MD5 says' in p.stderr, \
        p.stderr
    if wvunpack:
        p = subprocess.run([wvunpack, '-v', '-m',
                            os.path.join(lying, '01.wv')],
                           capture_output=True, env=TOOL_ENV)
        assert b'MD5 signatures should match, but do not' in p.stderr, \
            p.stderr

    # Fast: a WavPack file that says so, the same audio.
    fast = os.path.join(work, 'wavpack-fast')
    run(madrip, 'rip', '-q', '-m', 'none', '--verify', 'none', '-d', cue,
        '-t', '1', '-f', 'wavpack', '-O', 'wavpack:level=0', '-O',
        'wavpack:extra=2', '-O', 'wavpack:md5=false', '-o', fast, '-n',
        '%tracknumber%')
    assert wavpack_md5(os.path.join(fast, '01.wv')) is None
    if wvunpack:
        info = subprocess.run([wvunpack, '-s', os.path.join(fast, '01.wv')],
                              capture_output=True, check=True,
                              env=TOOL_ENV).stdout.decode()
        assert 'fast' in info and 'extra' in info, info
    p = run(madrip, 'rip', '-q', '-m', 'none', '--verify', 'none', '-d', cue,
            '-t', '1', '-f', 'wavpack', '-O', 'wavpack:level=4', '-o', fast,
            expect=2)
    assert b'level is 0 to 3' in p.stderr, p.stderr

    # Standard output: no going back, the length given at the start.
    p = subprocess.run([madrip, 'rip', '-q', '-m', 'none', '--verify',
                        'none', '-d', cue, '-t', '1', '-f', 'wavpack', '-o',
                        '-'], capture_output=True)
    assert p.returncode == 0, p.stderr
    piped = os.path.join(work, 'piped.wv')
    with open(piped, 'wb') as f:
        f.write(p.stdout)
    assert wavpack_md5(piped) == want
    if wvunpack:
        p = subprocess.run([wvunpack, '-q', '-v', piped], capture_output=True,
                           env=TOOL_ENV)
        assert p.returncode == 0, p.stderr
    if ffmpeg and sys.byteorder == 'little':
        pcm = subprocess.run([ffmpeg, '-v', 'error', '-i', piped, '-f',
                              's16le', '-'], capture_output=True, check=True,
                             env=TOOL_ENV).stdout
        assert pcm == track_bytes(1)


def check_aiff(madrip, cue, work, track_bytes):
    """AIFF: the samples big-endian 54 bytes in, exactly the track; an ID3
    chunk after them, which FFmpeg and mutagen read, ReplayGain's added
    once the album's was known; madrip verify reads the files back; and
    to standard output, the header's length fixed by nothing."""
    out = os.path.join(work, 'aiff')
    run(madrip, 'rip', '-q', '-m', 'cdtext', '--verify', 'none', '-d', cue,
        '-f', 'aiff', '-o', out, '-n', '%tracknumber%', '-T',
        'COMMENT=hello')
    path = os.path.join(out, '01.aiff')
    data = read_file(path)
    audio_bytes = track_bytes(1)
    big = bytes(b for i in range(0, len(audio_bytes), 2)
                for b in (audio_bytes[i + 1], audio_bytes[i]))
    assert data[:4] == b'FORM' and data[8:16] == b'AIFFCOMM', data[:16]
    assert int.from_bytes(data[4:8], 'big') == len(data) - 8
    assert int.from_bytes(data[22:26], 'big') == len(audio_bytes) // 4
    assert data[38:42] == b'SSND', data[38:42]
    assert data[54:54 + len(big)] == big
    assert data[54 + len(big):][:4] == b'ID3 ', data[54 + len(big):][:8]
    sheet = [f for f in os.listdir(out) if f.endswith('.cue')]
    text = read_file(os.path.join(out, sheet[0])).decode()
    assert 'FILE "01.aiff" AIFF' in text, text
    err = run(madrip, 'verify', '--verify', 'none',
              os.path.join(out, sheet[0])).stderr.decode()
    assert "NOT the log's" not in err and "as the log's" in err, err

    # A byte of a track's audio changed, then of another's (not track 2,
    # de-emphasised, whose CRC32 isn't checked): the summary counts them,
    # in the singular for one.
    def flip(name):
        with open(os.path.join(out, name), 'r+b') as f:
            f.seek(54 + 1000)
            b = f.read(1)
            f.seek(-1, 1)
            f.write(bytes([b[0] ^ 1]))
    flip('01.aiff')
    err = run(madrip, 'verify', '--verify', 'none', os.path.join(out, sheet[0]),
              expect=3).stderr.decode()
    assert "1 track's CRC32 is not the log's" in err, err
    flip('03.aiff')
    err = run(madrip, 'verify', '--verify', 'none', os.path.join(out, sheet[0]),
              expect=3).stderr.decode()
    assert "2 tracks' CRC32s are not the log's" in err, err
    flip('01.aiff')
    flip('03.aiff')

    ffmpeg = shutil.which('ffmpeg')
    ffprobe = shutil.which('ffprobe')
    if ffmpeg and ffprobe:
        pcm = subprocess.run([ffmpeg, '-v', 'error', '-i', path, '-f',
                              's16le', '-'], capture_output=True, check=True,
                             env=TOOL_ENV).stdout
        assert pcm == audio_bytes, (len(pcm), len(audio_bytes))
        tags = subprocess.run([ffprobe, '-v', 'error', '-show_entries',
                               'format_tags', '-of', 'default=nw=1', path],
                              capture_output=True, check=True,
                              env=TOOL_ENV).stdout.decode()
        tags = dict(line[4:].split('=', 1) for line in tags.splitlines())
        tags = {k.upper(): v for k, v in tags.items()}
        assert tags.get('TITLE') == 'First', tags
    try:
        import mutagen.aiff
        tags = mutagen.aiff.AIFF(path).tags
        assert str(tags['TIT2']) == 'First', tags
        assert any(str(v) == 'hello' for k, v in tags.items()
                   if k.startswith('COMM')), tags
        for key in ('REPLAYGAIN_TRACK_GAIN', 'REPLAYGAIN_ALBUM_GAIN'):
            assert re.fullmatch(r'-?\d+\.\d\d dB',
                                str(tags['TXXX:' + key])), tags
    except ImportError:
        pass

    # Standard output: the header written once, with the expected length.
    p = subprocess.run([madrip, 'rip', '-q', '-m', 'none', '--verify',
                        'none', '-d', cue, '-t', '1', '-f', 'aiff', '-o',
                        '-'], capture_output=True)
    assert p.returncode == 0, p.stderr
    assert p.stdout[54:54 + len(big)] == big


def check_wav_tags(madrip, cue, work, track_bytes):
    """WAV with tags=true: the samples 44 bytes in, exactly the track,
    and after them tags FFmpeg and mutagen read, ReplayGain's added in
    place once the album's was known."""
    out = os.path.join(work, 'wav-tags')
    run(madrip, 'rip', '-q', '-m', 'cdtext', '--verify', 'none', '-d', cue,
        '-f', 'wav', '-O', 'wav:tags=true', '-o', out, '-n', '%tracknumber%',
        '-T', 'COMMENT=hello')
    path = os.path.join(out, '01.wav')
    data = read_file(path)
    audio_bytes = track_bytes(1)
    assert data[:4] == b'RIFF' and data[8:12] == b'WAVE', data[:12]
    assert int.from_bytes(data[4:8], 'little') == len(data) - 8
    assert data[36:40] == b'data', data[36:40]
    assert data[44:44 + len(audio_bytes)] == audio_bytes
    tail = data[44 + len(audio_bytes):]
    assert tail[:4] == b'LIST' and b'INFO' in tail[:12], tail[:12]
    assert b'id3 ' in tail, tail[:64]
    # Untagged, as before: no more than the header and the samples.
    plain = os.path.join(work, 'wav-plain')
    run(madrip, 'rip', '-q', '-m', 'cdtext', '--verify', 'none', '-d', cue,
        '-f', 'wav', '-o', plain, '-n', '%tracknumber%')
    assert len(read_file(plain, '01.wav')) == 44 + len(audio_bytes)

    ffmpeg = shutil.which('ffmpeg')
    ffprobe = shutil.which('ffprobe')
    if ffmpeg and ffprobe:
        pcm = subprocess.run([ffmpeg, '-v', 'error', '-i', path, '-f',
                              's16le', '-'], capture_output=True, check=True,
                             env=TOOL_ENV).stdout
        assert pcm == audio_bytes, (len(pcm), len(audio_bytes))
        tags = subprocess.run([ffprobe, '-v', 'error', '-show_entries',
                               'format_tags', '-of', 'default=nw=1', path],
                              capture_output=True, check=True,
                              env=TOOL_ENV).stdout.decode()
        tags = dict(line[4:].split('=', 1) for line in tags.splitlines())
        tags = {k.upper(): v for k, v in tags.items()}
        assert tags.get('TITLE') == 'First', tags
        assert tags.get('COMMENT') == 'hello', tags
    try:
        import mutagen.wave
    except ImportError:
        return
    tags = mutagen.wave.WAVE(path).tags
    assert str(tags['TIT2']) == 'First', tags
    for key in ('REPLAYGAIN_TRACK_GAIN', 'REPLAYGAIN_ALBUM_GAIN'):
        assert re.fullmatch(r'-?\d+\.\d\d dB', str(tags['TXXX:' + key])), tags


def mp4_atoms(data, start, end):
    """The atoms from start to end: {type: (body's start, end)}, the last
    of a type."""
    out = {}
    p = start
    while p + 8 <= end:
        size, kind = struct.unpack('>I4s', data[p:p + 8])
        head = 8
        if size == 1:
            size, head = struct.unpack('>Q', data[p + 8:p + 16])[0], 16
        elif size == 0:
            size = end - p
        assert size >= head and p + size <= end, (kind, p, size)
        out[kind.decode('latin-1')] = (p + head, p + size)
        p += size
    assert p == end, (p, end)
    return out


def check_alac(madrip, cue, work, track_bytes):
    """ALAC, madrip's own: exactly the tracks, as Apple's afconvert (on
    macOS) and FFmpeg decode them; tagged, ReplayGain's added once the
    album's was known; and madrip verify reads them back."""
    out = os.path.join(work, 'alac')
    run(madrip, 'rip', '-q', '-m', 'cdtext', '--verify', 'none', '-d', cue,
        '-f', 'alac,wav', '-o', out, '-n', '%tracknumber%',
        '-T', 'COMMENT=hello')
    files = sorted(audio(os.path.join(out, 'alac')))
    assert files == ['01.m4a', '02.m4a', '03.m4a'], files
    path = os.path.join(out, 'alac', '01.m4a')
    data = read_file(path)
    assert data[4:8] == b'ftyp', data[:16]

    # Apple's decoder, and FFmpeg's: the samples exactly.
    if shutil.which('afconvert'):
        wav = os.path.join(work, 'alac-01.wav')
        subprocess.run(['afconvert', '-f', 'WAVE', '-d', 'LEI16', path, wav],
                       check=True, env=TOOL_ENV)
        decoded = read_file(wav)
        at = decoded.index(b'data') + 8
        assert decoded[at:] == track_bytes(1), (len(decoded) - at,
                                                len(track_bytes(1)))
        info = subprocess.run(['afinfo', path], capture_output=True,
                              check=True, env=TOOL_ENV).stdout.decode()
        print(info)
        assert 'alac' in info and 'from 16-bit source' in info, info
        assert f'{len(track_bytes(1)) // 4} valid frames' in info, info
    ffmpeg = shutil.which('ffmpeg')
    if ffmpeg and sys.byteorder == 'little':
        decoded = subprocess.run(
            [ffmpeg, '-v', 'error', '-i', path, '-map', '0:a', '-f', 's16le',
             '-'], capture_output=True, check=True, env=TOOL_ENV).stdout
        assert decoded == track_bytes(1), (len(decoded),
                                           len(track_bytes(1)))

    # The tags, where iTunes has them.
    top = mp4_atoms(data, 0, len(data))
    moov = mp4_atoms(data, *top['moov'])
    udta = mp4_atoms(data, *moov['udta'])
    meta = udta['meta']
    ilst = mp4_atoms(data, meta[0] + 4, meta[1])['ilst']
    items = {}
    p = ilst[0]
    while p < ilst[1]:
        size = struct.unpack('>I', data[p:p + 4])[0]
        kind = data[p + 4:p + 8].decode('latin-1')
        body = data[p + 8:p + size]
        if kind == '----':
            name_at = body.index(b'name') + 8
            name_len = struct.unpack('>I', body[name_at - 12:name_at - 8])[0]
            kind = body[name_at:name_at - 12 + name_len].decode()
        items[kind] = body[body.index(b'data') + 12:]
        p += size
    assert items['\xa9nam'] == 'First'.encode(), items
    assert items['\xa9cmt'] == b'hello', items
    assert items['trkn'][:6] == b'\0\0\0\x01\0\x03', items['trkn']
    for key in ('replaygain_track_gain', 'replaygain_album_gain'):
        assert re.fullmatch(rb'-?\d+\.\d\d dB', items[key]), items

    # madrip verify, through madrip's decoder: as the log has them.
    sheet = [f for f in os.listdir(os.path.join(out, 'alac'))
             if f.endswith('.cue')]
    assert len(sheet) == 1, sheet
    err = run(madrip, 'verify', '--verify', 'none',
              os.path.join(out, 'alac', sheet[0])).stderr.decode()
    assert "NOT the log's" not in err and "as the log's" in err, err
    # Standard output cannot have one: moov comes after the audio.
    p = subprocess.run([madrip, 'rip', '-q', '-m', 'none', '--verify',
                        'none', '-d', cue, '-t', '1', '-f', 'alac', '-o',
                        '-'], capture_output=True)
    assert p.returncode != 0 and b'standard output' in p.stderr, p.stderr


def check_opus(madrip, cue, work, track_bytes):
    """Opus: gapless at 48 kHz, tagged, with R128 gains written in place,
    or the file written again when they do not fit (padding=0)."""
    ffmpeg = shutil.which('ffmpeg')
    ffprobe = shutil.which('ffprobe')
    for padding in ('4096', '0'):
        out = os.path.join(work, 'opus-' + padding)
        run(madrip, 'rip', '-q', '-m', 'cdtext', '--verify', 'none',
            '-d', cue, '-f', 'opus', '-O', 'opus:padding=' + padding,
            '-o', out, '-n', '%tracknumber%', '-T', 'COMMENT=hello')
        path = os.path.join(out, '02.opus')
        with open(path, 'rb') as f:
            head = f.read(64)
        assert head[:4] == b'OggS' and b'OpusHead' in head, head
        if not ffmpeg or not ffprobe:
            continue
        # Gapless: decoded, exactly the track's length at 48 kHz.
        pcm = subprocess.run([ffmpeg, '-v', 'error', '-i', path, '-f',
                              's16le', '-'], capture_output=True, check=True,
                             env=TOOL_ENV).stdout
        want = len(track_bytes(2)) // 4 * 48000 // 44100
        assert len(pcm) // 4 == want, (len(pcm) // 4, want)
        errors = subprocess.run([ffmpeg, '-v', 'warning', '-i', path, '-f',
                                 'null', '-'], capture_output=True,
                                env=TOOL_ENV).stderr
        assert not errors, errors
        tags = subprocess.run([ffprobe, '-v', 'error', '-show_entries',
                               'stream_tags', '-of', 'default=nw=1', path],
                              capture_output=True, check=True,
                              env=TOOL_ENV).stdout.decode()
        tags = dict(line[4:].split('=', 1) for line in tags.splitlines())
        tags = {k.upper(): v for k, v in tags.items()}
        assert tags['TITLE'] == 'Second', tags
        assert tags['COMMENT'] == 'hello', tags
        for key in ('R128_TRACK_GAIN', 'R128_ALBUM_GAIN'):
            assert re.fullmatch(r'-?\d+', tags[key]), tags
        assert not any(k.startswith('REPLAYGAIN_') for k in tags), tags


def check_htoa(madrip, cue, work, disc):
    """Audio before track 1's INDEX 01: track 0, which the cue sheet
    begins track 1 in; silence there is its PREGAP."""
    here = os.path.dirname(cue)
    hidden = 100 * SECTOR  # make_image.py's HTOA
    name = 'The Testers - Noise Café'
    base = ('rip', '-q', '-m', 'cdtext', '--verify', 'none', '-f', 'pcm',
            '-n', '%tracknumber%')

    out = os.path.join(work, 'htoa')
    run(madrip, *base, '-d', os.path.join(here, 'htoa.cue'), '-o', out)
    assert sorted(audio(out)) == ['00.pcm', '01.pcm', '02.pcm', '03.pcm'], \
        audio(out)
    assert read_file(out, '00.pcm') == disc[:hidden]
    assert read_file(out, '01.pcm') == disc[hidden:450 * SECTOR]
    sheet = os.path.join(out, name + '.cue')
    text = read_file(sheet).decode()
    assert text.index('FILE "00.pcm"') < text.index('TRACK 01') < \
        text.index('INDEX 00 00:00:00\r\nFILE "01.pcm"'), text
    # Read as players do, where every index is on the disc.
    assert cue_layout(sheet) == [(1, 0, 100), (2, 300, 450),
                                 (3, 1500, 1500)], cue_layout(sheet)
    log = read_file(out, name + '.log').decode()
    assert 'Before track 1: 00:01.25 of audio: ripped as track 0' in log, log
    assert 'has none of what is before track 1' in log, log
    # Its file alone left there: not written over, nothing read.
    for f in os.listdir(out):
        if f != '00.pcm':
            os.remove(os.path.join(out, f))
    p = run(madrip, *base, '-d', os.path.join(here, 'htoa.cue'), '-o', out,
            expect=1)
    assert '00.pcm is there already: ' in p.stderr.decode(), p.stderr
    assert os.listdir(out) == ['00.pcm'], os.listdir(out)

    out = os.path.join(work, 'htoa-silent')
    run(madrip, *base, '-d', os.path.join(here, 'htoa-silent.cue'), '-o', out)
    assert sorted(audio(out)) == ['01.pcm', '02.pcm', '03.pcm'], audio(out)
    text = read_file(out, name + '.cue').decode()
    assert '    PREGAP 00:01:25\r\n    INDEX 01 00:00:00' in text, text
    assert 'of digital silence: the cue sheet\'s PREGAP' in \
        read_file(out, name + '.log').decode()

    # Not track 1: not read.
    out = os.path.join(work, 'htoa-some')
    run(madrip, *base, '-d', os.path.join(here, 'htoa.cue'), '-o', out,
        '-t', '2')
    assert audio(out) == ['02.pcm'], audio(out)
    assert 'Before track 1: not read' in \
        read_file(out, name + ' (track 2).log').decode()


def check_single_file(madrip, cue, work, disc):
    """One file for the disc, what is before track 1 included, with a cue
    sheet of every track's place in it."""
    here = os.path.dirname(cue)
    name = 'The Testers - Noise Café'
    base = ('rip', '-q', '-m', 'cdtext', '--verify', 'none', '-f', 'pcm',
            '--single-file', '--deemphasis', 'never')
    for image, layout in (('disc.cue', [(1, 0, 0), (2, 300, 450),
                                        (3, 1500, 1500)]),
                          ('htoa.cue', [(1, 0, 100), (2, 300, 450),
                                        (3, 1500, 1500)])):
        out = os.path.join(work, 'single-' + image[:-4])
        run(madrip, *base, '-d', os.path.join(here, image), '-o', out)
        # In the album's directory, as the tracks would be.
        assert os.listdir(out) == [name + ' [CD PCM]'], os.listdir(out)
        out = os.path.join(out, name + ' [CD PCM]')
        assert files_under(out) == sorted([name + '.cue', name + '.log',
                                           name + '.pcm']), files_under(out)
        assert read_file(out, name + '.pcm') == disc
        sheet = os.path.join(out, name + '.cue')
        assert read_file(sheet).count(b'FILE ') == 1
        assert cue_layout(sheet) == layout, (image, cue_layout(sheet))
        log = read_file(out, name + '.log').decode()
        assert 'Layout:         one file for the disc' in log, log
        assert 'Result:       3 of 3 tracks read exactly' in log, log
    # Several formats: a directory each, with its own cue sheet, of its
    # own file, and the log.
    out = os.path.join(work, 'single-formats')
    run(madrip, *base[:-5], '-f', 'pcm,wav', *base[-3:], '-d', cue, '-o', out)
    for ext in ('pcm', 'wav'):
        album = os.path.join(out, f'{name} [CD {ext.upper()}]')
        assert files_under(album) == sorted(
            [name + '.cue', name + '.log', f'{name}.{ext}']), \
            files_under(album)
        sheet = read_file(album, name + '.cue').decode()
        assert f'FILE "{name}.{ext}"' in sheet and sheet.count('FILE ') == 1, \
            sheet
    assert sorted(os.listdir(out)) == [f'{name} [CD PCM]',
                                       f'{name} [CD WAV]'], os.listdir(out)
    # It is the whole disc: no tracks to choose.
    run(madrip, *base, '-d', cue, '-o', os.path.join(work, 'single-t'),
        '-t', '2', expect=2)


def check_secure_reads(madrip, cue, work, disc, track_bytes):
    """Secure reads, no database asked: every track read again after the
    disc's first pass, until enough reads agree; the files as one read's.
    Re-read (two plain reads, whole; a third pass of the sectors alone),
    paranoia with two (its reads), the disc's one file written in order
    whatever order tracks finish in; and the passes each takes."""
    base = ('rip', '-m', 'none', '--verify', 'none', '-f', 'pcm', '-n',
            '%tracknumber%', '--deemphasis', 'never', '-d', cue)
    for name, args, kinds in (
            ('reread', [], ['plain'] * 2),  # the default
            ('reread3', ['--secure-read', 're-read', '--passes', '3'],
             ['plain'] * 2),
            ('paranoia2', ['--secure-read', 'paranoia', '--passes', '2'],
             ['paranoia'] * 2)):
        out = os.path.join(work, 'secure-' + name)
        p = run(madrip, *base, *args, '-o', out)
        err = p.stderr.decode()
        assert err.index('read again') < err.index('Track 01'), err
        for n in (1, 2, 3):
            assert read_file(out, f'{n:02d}.pcm') == track_bytes(n), n
        log = read_file(out, next(f for f in os.listdir(out)
                                  if f.endswith('.log'))).decode()
        for n in (1, 2, 3):
            crc = re.search(rf'Track {n:02d}\n(?:.*\n)*?  CRC32: +(\w+)',
                            log).group(1)
            reads = re.search(
                rf'Track {n:02d}\n(?:.*\n)*?  Reads: +((?:.*\n)+?)'
                r'  (?:Agreeing|Sectors):', log).group(1)
            got = re.findall(r'([0-9A-F]{8}), (plain|paranoia)', reads)
            assert got == [(crc, k) for k in kinds], (name, n, got)
        if name.startswith('reread'):
            passes = 3 if name == 'reread3' else 2
            assert log.count(f'  Sectors:      each read alike {passes} '
                             'times\n') == 3, log
        else:
            assert log.count(f'  Agreeing:     {len(kinds)} of '
                             f"{len(kinds)} reads give the kept read's "
                             'CRC32\n') == 3, log
        # A disc image has no cache to read past.
        assert 'Cache:' not in log and 'cache' not in err, err
        assert 'Result:       3 of 3 tracks read exactly' in log, log
        assert not [f for f in os.listdir(out) if '.madrip-read' in f]

    # Re-read, sector by sector: 20 sectors of track 2 (sectors 600 to
    # 619 of the disc) read wrong their first READS times, otherwise each
    # time (MADRIP_TEST_FLAKY, which only disc images heed).  Only they
    # are read again, until two reads of each agree; those that never do
    # within four reads are read once more (paranoia, which is off for
    # images).  The file is right each time.
    reread = (*base, '--secure-read', 're-read')
    for flaky, rereads, rounds, last in () if not HOOKS else (('600:20:1', 20, 1, False),
                                        ('600:20:2', 40, 2, False),
                                        ('600:20:2:c2', 40, 2, False),
                                        ('600:20:4', 40, 2, True)):
        out = os.path.join(work, 'secure-flaky-' + flaky.replace(':', '-'))
        env = dict(os.environ, MADRIP_TEST_FLAKY=flaky)
        run(madrip, *reread, '-o', out, env=env)
        for n in (1, 2, 3):
            assert read_file(out, f'{n:02d}.pcm') == track_bytes(n), \
                (flaky, n)
        log = read_file(out, next(f for f in os.listdir(out)
                                  if f.endswith('.log'))).decode()
        two = log[log.index('Track 02'):log.index('Track 03')]
        crc = re.search(r'  CRC32: +(\w+)', two).group(1)
        rs = 's' if rounds > 1 else ''
        assert (f'  Sectors:      20 read differently, or flagged by C2: '
                f'{rereads} read again in {rounds} round{rs}, until 2 '
                'reads of each agreed') in two, (flaky, two)
        assert f'  Kept:         {crc}: the second read' in two, two
        assert ('  Last read:    20 sectors' in two) == last, two
        assert ('C2 pointers flagging 20 sectors' in two) == \
            flaky.endswith('c2'), two
        # The others read alike, and nothing left behind.
        assert log.count('  Sectors:      each read alike 2 times') == 2
        assert 'Result:       3 of 3 tracks read exactly' in log, log
        assert not [f for f in os.listdir(out) if '.madrip-read' in f]

    # The disc's one file: every track written in its place.
    out = os.path.join(work, 'secure-single')
    run(madrip, 'rip', '-q', '-m', 'none', '--verify', 'none', '-f', 'pcm',
        '--single-file', '--deemphasis', 'never', '--secure-read',
        're-read', '-d', cue, '-o', out)
    pcm = [f for f in files_under(out) if f.endswith('.pcm')]
    assert len(pcm) == 1 and read_file(out, pcm[0]) == disc, pcm
    assert not [f for f in files_under(out) if '.madrip-read' in f]

    # Passes out of bounds, or a kind not known, refused.
    for args, says in ((['--secure-read', 're-read', '--passes', '1'],
                        b'passes: 2 to 8 reads that agree, not 1'),
                       (['--passes', '9'], b'passes'),
                       (['--secure-read', 'twice'], b'secure-read')):
        p = run(madrip, *base, *args, '-o', os.path.join(work, 'secure-x'),
                expect=2)
        assert says in p.stderr, (args, p.stderr)


def check_test_mode(madrip, cue, work):
    """--test reads and checks as a rip does, secure reads included, and
    writes nothing: not even for formats given, or one file for the
    disc; its directory, made for the reads' temporary files, is left
    empty."""
    out = os.path.join(work, 'test-mode', 'sub')
    env = dict(os.environ, MADRIP_TEST_FLAKY='600:20:2')
    p = run(madrip, 'rip', '--test', '-m', 'none', '--verify', 'none',
            '--secure-read', 're-read', '-f', 'flac,mp3', '--single-file',
            '-d', cue, '-o', out, env=env)
    err = p.stderr.decode()
    assert os.path.isdir(out) and not os.listdir(out), os.listdir(out)
    assert 'Test: 3 of 3 tracks read exactly; nothing was written' in err, \
        err
    assert err.count('Track 0') == 3, err
    assert ('20 sectors read differently' in err) == HOOKS, err
    assert 'ReplayGain' not in err, err


def check_deemphasis(madrip, cue, work, track_bytes):
    """Track 2 is flagged pre-emphasised: de-emphasised by default, with
    its cue sheet's FLAGS PRE left out; kept as read with never; track 1
    too with force.  The checksums are of the audio as read."""
    name = 'The Testers - Noise Café'
    base = ('rip', '-q', '-m', 'cdtext', '--verify', 'none', '-f', 'pcm',
            '-n', '%tracknumber%', '-d', cue)
    crcs = {}
    for mode in ('auto', 'never', 'force'):
        out = os.path.join(work, 'emphasis-' + mode)
        args = () if mode == 'auto' else ('--deemphasis', mode)
        run(madrip, *base, '-o', out, *args)
        two = read_file(out, '02.pcm')
        assert len(two) == len(track_bytes(2))
        assert (two == track_bytes(2)) == (mode == 'never'), mode
        assert (read_file(out, '01.pcm') == track_bytes(1)) == \
            (mode != 'force'), mode
        sheet = read_file(out, name + '.cue').decode()
        flags = re.search(r'TRACK 02 AUDIO.*?FLAGS ([^\r]*)', sheet,
                          re.S).group(1)
        assert flags == ('DCP PRE' if mode == 'never' else 'DCP'), \
            (mode, flags)
        log = read_file(out, name + '.log').decode()
        assert ('pre-emphasis, in the TOC; de-emphasised as written' in log) \
            == (mode != 'never'), log
        crcs[mode] = re.findall(r'CRC32:\s+([0-9A-F]{8})', log)
    # The audio as read, whatever is written.
    assert crcs['auto'] == crcs['never'] == crcs['force'], crcs


def check_track_tags(madrip, cue, work):
    """--track-tag: one track's tags over the release's; "" takes one
    out."""
    out = os.path.join(work, 'track-tags')
    run(madrip, 'rip', '-q', '-m', 'cdtext', '--verify', 'none', '-f', 'pcm',
        '-d', cue, '-o', out, '-n', '%tracknumber%[ - %title%]',
        '--track-tag', '2:TITLE=Two, Edited', '--track-tag', '3:TITLE=')
    assert audio(out) == ['01 - First.pcm', '02 - Two, Edited.pcm',
                          '03.pcm'], audio(out)
    sheet = read_file(out, 'The Testers - Noise Café.cue').decode()
    assert 'TITLE "Two, Edited"' in sheet and 'TITLE "Third"' not in sheet
    # MusicBrainz's vocabulary, for the tags that have one.
    for bad in (('-T', 'GENRE=nonsense'), ('--track-tag', '1:DATE=1999-13'),
                ('-T', 'RELEASECOUNTRY=UK')):
        run(madrip, 'rip', '-q', '-m', 'none', '--verify', 'none', '-d', cue,
            '-o', out, *bad, expect=2)
    for bad in ('x:TITLE=a', '2TITLE=a', '2:=a', '100:TITLE=a'):
        run(madrip, 'rip', '-q', '-m', 'none', '--verify', 'none', '-d', cue,
            '-o', out, '--track-tag', bad, expect=2)


def check_data_tracks(madrip, cue, work):
    """--data-tracks raw and iso: the data track's raw sectors, and its
    user data without the run-out, its file system's addresses counted
    from the track (as the same file system at LSN 0); an Enhanced CD's
    last, a mixed-mode disc's first."""
    import importlib.util
    spec = importlib.util.spec_from_file_location(
        'make_image', os.path.join(os.path.dirname(__file__), 'make_image.py'))
    image = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(image)
    here = os.path.dirname(cue)
    # A Mac hybrid: its HFS side is kept raw, whatever was asked.
    raw, _ = image.data_track(2, 2200, hfs=True)
    for kind in ('iso', 'directory'):
        out = os.path.join(work, f'data-hybrid-{kind}')
        run(madrip, 'rip', '-q', '-m', 'none', '--verify', 'none',
            '-f', 'pcm', '-n', '%tracknumber%', '--data-tracks', kind,
            '-d', os.path.join(os.path.dirname(cue), 'hybrid.cue'), '-o', out)
        assert read_file(out, f'Unknown Artist - {UA} - '
                              'Track 04.bin') == raw
        log = read_file(out, f'Unknown Artist - {UA}.log').decode()
        assert 'HFS:          a Mac hybrid: kept raw, whole' in log, log
        assert not [f for f in os.listdir(out)
                    if f.endswith(('.iso', '.part')) or 'Track 04' in f and
                    not f.endswith('.bin')], os.listdir(out)
        # The data track's file alone left there: not written over.
        for f in os.listdir(out):
            if not f.endswith('.bin'):
                os.remove(os.path.join(out, f))
        p = run(madrip, 'rip', '-q', '-m', 'none', '--verify', 'none',
                '-f', 'pcm', '-n', '%tracknumber%', '--data-tracks', kind,
                '-d', os.path.join(os.path.dirname(cue), 'hybrid.cue'),
                '-o', out, expect=1)
        assert 'Track 04.bin is there already: ' in p.stderr.decode(), \
            p.stderr
    # A Mac hybrid as Toast made them, its HFS volume where its map says:
    # an ISO in either mode, which mounts as either side.
    for kind in ('iso', 'directory'):
        out = os.path.join(work, f'data-hybrid-hfs-{kind}')
        run(madrip, 'rip', '-q', '-m', 'none', '--verify', 'none',
            '-f', 'pcm', '-n', '%tracknumber%', '--data-tracks', kind,
            '-d', os.path.join(os.path.dirname(cue), 'hybrid-hfs.cue'),
            '-o', out)
        iso = read_file(out, f'Unknown Artist - {UA} - '
                             'Track 04.iso')
        assert iso[0:2] == b'ER' and iso[512:514] == b'PM', iso[:16]
        assert iso[16 * 2048 + 1:16 * 2048 + 6] == b'CD001'
        at = image.HFS_SECTOR * 2048 + 1024
        assert iso[at:at + 2] == b'BD', iso[at:at + 2]
        log = read_file(out, f'Unknown Artist - {UA}.log').decode()
        assert 'HFS:          a Mac hybrid: kept as an ISO' in log, log
        assert not [f for f in os.listdir(out)
                    if f.endswith(('.bin', '.part'))], os.listdir(out)
    # The data track alone: in the album's directory, where the audio
    # would go by the naming (the default's), not the base directory.
    out = os.path.join(work, 'data-alone')
    run(madrip, 'rip', '-q', '-m', 'none', '--verify', 'none',
        '--data-tracks', 'iso', '-t', '4',
        '-d', os.path.join(here, 'enhanced.cue'), '-o', out)
    album_dir = f'Unknown Artist - {UA} [CD FLAC]'
    album = os.path.join(out, album_dir)
    assert os.listdir(out) == [album_dir], os.listdir(out)
    assert os.path.exists(os.path.join(
        album, f'Unknown Artist - {UA} - Track 04.iso')), \
        os.listdir(album)
    log = read_file(album,
                    f'Unknown Artist - {UA} (track 4).log').decode()
    assert 'Result:       1 data track kept, every sector as its EDC says' \
        in log, log
    assert 'Verified:' not in log.split('Track 04')[-1], log
    # A name not ASCII alone: the log's File: line read back as the UTF-8
    # it is, so madrip verify finds the data track's file.
    out = os.path.join(work, 'data-utf8')
    run(madrip, 'rip', '-q', '-m', 'none', '--verify', 'none',
        '-f', 'pcm', '-n', '%tracknumber%', '--data-tracks', 'raw',
        '-T', 'ALBUMARTIST=X', '-T', 'ALBUM=Noise Café',
        '-d', os.path.join(here, 'enhanced.cue'), '-o', out)
    err = run(madrip, 'verify', '--verify', 'none',
              os.path.join(out, 'X - Noise Café.cue')).stderr.decode()
    after = err.split('Track 04: data, Mode 2, raw')[1]
    assert 'Noise Café - Track 04.bin' in after, err
    assert "as the log's" in after and 'NOT there' not in after, err
    # A data sector misread (its EDC does not match, read after read):
    # kept as read, but not exact.
    out = os.path.join(work, 'data-misread')
    p = run(madrip, 'rip', '-q', '-m', 'none', '--verify', 'none',
            '--data-tracks', 'raw', '-t', '4',
            '-d', os.path.join(here, 'misread.cue'), '-o', out, expect=3)
    assert b'1 sector is not as its EDC says' in p.stderr, p.stderr
    log = read_file(out, f'Unknown Artist - {UA} [CD FLAC]',
                    f'Unknown Artist - {UA} (track 4).log').decode()
    assert 'EDC:          1 of ' in log and 'NOT as their EDC says' in log, log
    for name, mode, start, number in (('enhanced', 2, 2200, 4),
                                      ('mixed', 1, 0, 1)):
        ua = unknown_album(madrip, os.path.join(here, name + '.cue'))
        raw, _ = image.data_track(mode, start)
        _, user = image.data_track(mode, start, base=0)
        for kind, want in (('raw', raw), ('iso', user)):
            out = os.path.join(work, f'data-{name}-{kind}')
            run(madrip, 'rip', '-q', '-m', 'none', '--verify', 'none',
                '-f', 'pcm', '-n', '%tracknumber%', '--data-tracks', kind,
                '-d', os.path.join(here, name + '.cue'), '-o', out)
            ext = 'bin' if kind == 'raw' else 'iso'
            data = read_file(out, f'Unknown Artist - {ua} - '
                                  f'Track {number:02d}.{ext}')
            assert data == want, (name, kind, len(data), len(want))
            log = read_file(out, f'Unknown Artist - {ua}.log').decode()
            assert f'Track {number:02d} (data, Mode {mode}' in log, log
            assert ('Left out:     the last 2' in log) == \
                (name == 'enhanced' and kind == 'iso'), log
            # Every data sector's EDC checked (Form 2 run-out has none).
            checked = image.DATA - (image.RUN_OUT if mode == 2 else 0)
            assert f'EDC:          {checked} sectors, each as its EDC ' \
                   f'says' in log, log
            # Raw, it is in the cue sheet: a BINARY file of MODE1/2352 or
            # MODE2/2352, the audio after it with its pregap a PREGAP; an
            # Enhanced CD's after REM SESSION 02, the only one: the first
            # session has none.
            sheet = read_file(out, f'Unknown Artist - {ua}.cue')
            data_file = (f'FILE "Unknown Artist - {ua} - Track '
                         f'{number:02d}.bin" BINARY\r\n  TRACK '
                         f'{number:02d} MODE{mode}/2352\r\n    INDEX 01 '
                         f'00:00:00\r\n').encode()
            assert (data_file in sheet) == (kind == 'raw'), sheet
            sessions = kind == 'raw' and name == 'enhanced'
            assert sheet.count(b'REM SESSION') == sessions, sheet
            assert (b'REM SESSION 02\r\n' + data_file in sheet) == \
                sessions, sheet
            if name == 'mixed':
                after = (b'FILE "02.pcm" BINARY\r\n  TRACK 02 AUDIO\r\n'
                         b'    PREGAP 00:02:00\r\n    INDEX 01 00:00:00')
                assert (after in sheet) == (kind == 'raw'), sheet
            # 6 in each volume descriptor, El Torito's catalogue and its
            # entry, 8 in the path tables, 30 in the directories (two each
            # record, both-endian) with Rock Ridge's continuation area.
            if kind == 'iso':
                moved = ('Addresses:    52 moved 2200 sectors' if start
                         else 'Addresses:    count from the track already')
                assert moved in log, log
            # madrip verify checks it: every raw sector against its EDC,
            # the file against the log's CRC32; then a byte of its user
            # data changed since.
            sheet_path = os.path.join(out, f'Unknown Artist - {ua}.cue')
            path = os.path.join(out, f'Unknown Artist - {ua} - '
                                     f'Track {number:02d}.{ext}')
            heading = (f'Track {number:02d}: data, Mode {mode}, ' +
                       ('raw' if kind == 'raw' else 'its user data (an ISO)'))
            err = run(madrip, 'verify', '--verify', 'none',
                      sheet_path).stderr.decode()
            assert heading in err, err
            # (The audio tracks' CRCs are theirs: a data track's no longer
            # takes the place of the one before it.)
            assert "NOT the log's" not in err, err
            after = err.split(heading)[1]
            assert "as the log's" in after, err
            assert ('EDC: ' + str(checked) + ' sectors, each as its EDC '
                    'says') in after or kind != 'raw', err
            # Without the log, a mixed-mode disc's raw data track is the
            # cue sheet's, its mode too (TRACK 01 MODE1/2352).
            if name == 'mixed' and kind == 'raw':
                log_path = os.path.join(out, f'Unknown Artist - {ua}.log')
                os.rename(log_path, log_path + '.away')
                err = run(madrip, 'verify', '--verify', 'none',
                          sheet_path).stderr.decode()
                assert f'Track {number:02d}: data, Mode {mode}, raw' in err, \
                    err
                os.rename(log_path + '.away', log_path)
            with open(path, 'r+b') as f:
                f.seek(20 * (2352 if kind == 'raw' else 2048) + 100)
                b = f.read(1)
                f.seek(-1, 1)
                f.write(bytes([b[0] ^ 1]))
            err = run(madrip, 'verify', '--verify', 'none', sheet_path,
                      expect=3).stderr.decode()
            after = err.split(heading)[1]
            assert "NOT the log's" in after, err
            assert ('EDC: 1 of ' in after) == (kind == 'raw'), err
            assert '1 data track not as it was ripped' in err, err
            if name == 'mixed' and kind == 'iso':
                os.remove(path)
                err = run(madrip, 'verify', '--verify', 'none', sheet_path,
                          expect=3).stderr.decode()
                assert 'NOT there' in err.split(heading)[1], err
        # Its files, copied out: with Rock Ridge's names (make_image.py's
        # A.TXT is a.text), the ISO they came from gone.
        out = os.path.join(work, f'data-{name}-directory')
        run(madrip, 'rip', '-q', '-m', 'none', '--verify', 'none',
            '--data-tracks', 'directory', '-t', str(number),
            '-d', os.path.join(here, name + '.cue'), '-o', out)
        # In the album's directory, as the audio would be named.
        out = os.path.join(out, f'Unknown Artist - {ua} [CD FLAC]')
        files = os.path.join(out, f'Unknown Artist - {ua} - '
                                  f'Track {number:02d}')
        assert read_file(files, 'a.text') == user[29 * 2048:30 * 2048]
        assert read_file(files, 'DIR', 'B.TXT') == user[30 * 2048:32 * 2048]
        assert sorted(os.listdir(out)) == [
            f'Unknown Artist - {ua} (track {number}).log',
            f'Unknown Artist - {ua} - Track {number:02d}'], \
            os.listdir(out)
        # Only the data track, and none without --data-tracks.
        out = os.path.join(work, f'data-{name}-only')
        run(madrip, 'rip', '-q', '-m', 'none', '--verify', 'none',
            '--data-tracks', 'iso', '-t', str(number),
            '-d', os.path.join(here, name + '.cue'), '-o', out)
        album = os.path.join(out, f'Unknown Artist - {ua} [CD FLAC]')
        assert sorted(os.listdir(album)) == [
            f'Unknown Artist - {ua} (track {number}).log',
            f'Unknown Artist - {ua} - Track {number:02d}.iso'], \
            os.listdir(album)
        run(madrip, 'rip', '-q', '-m', 'none', '--verify', 'none',
            '-t', str(number), '-d', os.path.join(here, name + '.cue'),
            '-o', out, expect=2)


def check_stale_reads(madrip, cue, work):
    """Reads a stopped rip left behind: the track's own removed, an old
    one beside it too; a fresh one (another rip's, under way) and what is
    not a read kept."""
    out = os.path.join(work, 'stale')
    os.makedirs(out, exist_ok=True)
    names = {'01.pcm.01.madrip-read1': 0, 'other.flac.madrip-read2': 3600,
             'fresh.flac.madrip-read1': 0, 'notes.madrip-read1x': 3600}
    now = time.time()
    for name, age in names.items():
        with open(os.path.join(out, name), 'wb') as f:
            f.write(b'left behind')
        os.utime(os.path.join(out, name), (now - age, now - age))
    p = run(madrip, 'rip', '-m', 'none', '--verify', 'none', '-f', 'pcm',
            '-n', '%tracknumber%', '-t', '1', '-d', cue, '-o', out)
    assert b'2 reads left behind by a rip that was stopped removed' in \
        p.stderr, p.stderr
    left = sorted(os.listdir(out))
    assert 'fresh.flac.madrip-read1' in left and \
        'notes.madrip-read1x' in left, left
    assert not [f for f in left if f in ('01.pcm.01.madrip-read1',
                                         'other.flac.madrip-read2')], left


def check_verify_none(madrip, cue, work):
    """--verify none: no database asked, nothing verified, and the log says
    so; what is not a method, or is one twice, a usage error (double-read
    is no more)."""
    out = os.path.join(work, 'tc-plain')
    run(madrip, 'rip', '-q', '-m', 'none', '--verify', 'none', '-f', 'pcm',
        '--deemphasis', 'never', '-n', '%tracknumber%', '-d', cue, '-o', out)
    log = read_file(out, f'Unknown Artist - {UA}.log').decode()
    assert 'Verification:   none' in log, log
    assert 'AccurateRip:    not asked' in log, log
    assert 'C2 pointers:    none: a disc image' in log, log
    assert 'Read speed:     none: a disc image' in log, log
    assert '  Speed:' not in log, log
    # A speed asked of an image: nothing to set, nothing to warn of.
    p = run(madrip, 'rip', '-m', 'none', '--verify', 'none', '-f', 'pcm',
            '--speed', '8', '--paranoia-speed', 'max', '-t', '1', '-d', cue,
            '-o', os.path.join(work, 'tc-speed'))
    assert b'speed' not in p.stderr.lower(), p.stderr
    for bad in ('0', 'fast'):
        p = run(madrip, 'rip', '-q', '-m', 'none', '--speed', bad, '-d', cue,
                '-o', os.path.join(work, 'tc-bad'), expect=2)
        assert b'speed' in p.stderr, p.stderr
    assert log.count('  Verified:     no: no database asked') == 3, log
    assert 'Result:       3 of 3 tracks read exactly\n' in log, log
    for bad in ('fast', 'ctdb,ctdb', 'double-read'):
        p = run(madrip, 'rip', '-q', '-m', 'none', '--verify', bad, '-d', cue,
                '-o', os.path.join(work, 'tc-bad'), expect=2)
        assert b'verify' in p.stderr, p.stderr


def check_offline(madrip, cue, work):
    """--offline: the databases and MusicBrainz not asked, the CD-Text
    still read, and the log and madrip verify saying so; --timeout out of
    its range a usage error."""
    out = os.path.join(work, 'offline')
    p = run(madrip, 'rip', '--offline', '-f', 'pcm', '-n', '%tracknumber%',
            '--deemphasis', 'never', '-d', cue, '-o', out)
    err = p.stderr.decode()
    formats = run(madrip, 'formats').stdout.decode()
    network = not re.search(r'^musicbrainz .*not built', formats, re.M)
    for said in (*(['musicbrainz: not asked, offline'] if network else []),
                 'AccurateRip: not asked, offline',
                 'CTDB: not asked, offline',
                 'track 1 is not verified: no database asked, offline'):
        assert said in err, err
    assert 'warning' not in err.lower(), err
    logs = [os.path.join(d, f) for d, _, fs in os.walk(out) for f in fs
            if f.endswith('.log')]
    assert len(logs) == 1, logs
    with open(logs[0], encoding='utf-8') as f:
        log = f.read()
    assert 'AccurateRip:    not asked: offline' in log, log
    assert 'CTDB:           not asked: offline' in log, log
    assert log.count('  Verified:     no: no database asked, offline') == 3, \
        log
    assert 'Noise Caf' in logs[0], logs  # the CD-Text's album
    sheet = logs[0][:-len('.log')] + '.cue'
    # Nothing vouched for the tracks: 3, as when the databases cannot be
    # reached.
    err = run(madrip, 'verify', '--offline', sheet,
              expect=3).stderr.decode()
    assert 'AccurateRip: not asked: offline' in err, err
    assert 'CTDB:        not asked: offline' in err, err
    assert "as the log's" in err and "NOT the log's" not in err, err
    for bad in ('0', '601', 'soon'):
        p = run(madrip, 'lookup', '--timeout', bad, '-d', cue, expect=2)
        assert b'--timeout' in p.stderr, p.stderr


def check_after(madrip, cue, work):
    """--after: the command run after the rip, through the shell, what the
    rip made in its environment; its failure said, the rip's status kept."""
    out = os.path.join(work, 'after')
    seen = os.path.join(work, 'after-seen.json')
    script = os.path.join(work, 'after.py')
    write_text(script, 'import json, os, sys\n'
                       'json.dump({k: v for k, v in os.environ.items()\n'
                       '           if k.startswith("MADRIP_")},\n'
                       '          open(sys.argv[1], "w", encoding="utf-8"))\n')
    command = f'"{sys.executable}" "{script}" "{seen}"'
    p = run(madrip, 'rip', '-m', 'none', '--verify', 'none', '-f', 'pcm,wav',
            '-n', '%tracknumber%', '-d', cue, '-o', out, '--after', command)
    assert f'madrip: running {command}'.encode() in p.stderr, p.stderr
    with open(seen, encoding='utf-8') as f:
        env = json.load(f)
    log = os.path.join(out, 'pcm', f'Unknown Artist - {UA}.log')
    assert env['MADRIP_EXIT'] == '0', env
    assert env['MADRIP_TRACKS'] == '3', env
    same = os.path.normpath  # madrip's paths are /-separated everywhere
    assert same(env['MADRIP_LOG']) == same(log), (env, log)
    assert same(env['MADRIP_DIR']) == same(os.path.join(out, 'pcm')), env
    assert same(env['MADRIP_CUE']) == same(log[:-4] + '.cue'), env
    files = [same(f) for f in env['MADRIP_FILES'].split('\n')]
    assert len(files) == 6 and same(os.path.join(out, 'wav', '03.wav')) in \
        files, files
    assert env['MADRIP_DISCID'] == 'KG.NY06lnFMeS7Ks1mw0UPzgJX4-', env
    assert env['MADRIP_RELEASE'] == '' and env['MADRIP_ALBUM'] == '', env
    assert env['MADRIP_DEVICE'] == cue, env
    assert env['MADRIP_VERIFIED'] == '0' and env['MADRIP_UNVERIFIED'] == '0'
    # A command that fails is said; the rip's status is its own.
    p = run(madrip, 'rip', '-m', 'none', '--verify', 'none', '-f', 'pcm',
            '-t', '1', '--overwrite', '-n', '%tracknumber%', '-d', cue,
            '-o', out, '--after', 'exit 5')
    assert b'exit 5 exited with 5' in p.stderr, p.stderr
    # Not run for a rip that did not happen.
    p = run(madrip, 'rip', '-m', 'none', '--verify', 'none', '-f', 'pcm',
            '-t', '1', '-n', '%tracknumber%', '-d', cue, '-o', out,
            '--after', 'exit 5', expect=1)
    assert b'exited with' not in p.stderr, p.stderr


def check_indexes(madrip, cue, work):
    """Index points after INDEX 01, from the Q sub-channel of
    make_image.py's subchannel.toc: in the cue sheet, from each track's
    file's start, and in the log."""
    toc = os.path.join(os.path.dirname(cue), 'subchannel.toc')
    out = os.path.join(work, 'indexes')
    p = run(madrip, 'rip', '-m', 'none', '--verify', 'none', '-f', 'pcm',
            '-n', '%tracknumber%', '-d', toc, '-o', out)
    assert b'INDEX 02 begins at sector 899 to 900' in p.stderr, p.stderr
    name = f'Unknown Artist - {unknown_album(madrip, toc)}'
    sheet = read_file(out, f'{name}.cue').decode()
    assert ('FILE "02.pcm" BINARY\r\n    INDEX 01 00:00:00\r\n'
            '    INDEX 02 00:06:00\r\n    INDEX 03 00:10:00\r\n') in sheet, \
        sheet
    assert ('FILE "03.pcm" BINARY\r\n    INDEX 01 00:00:00\r\n'
            '    INDEX 02 00:06:50\r\n') in sheet, sheet
    log = read_file(out, f'{name}.log').decode()
    assert 'Track  2, INDEX 03: sector   1200, 00:10.00 into it' in log, log
    # A cue sheet with them is read back as ever.
    run(madrip, 'verify', '--verify', 'none',
        os.path.join(out, f'{name}.cue'))


def check_no_output(madrip, cue):
    """The output directory has no default: a rip, and watch --rip, stop
    without one, saying how to give it, and write nothing; a test, which
    writes nothing, needs none."""
    for args in (['rip', '-d', cue, '-m', 'none', '--verify', 'none'],
                 ['watch', '--rip', '-d', cue]):
        p = run(madrip, *args, expect=2)
        assert b'no output directory' in p.stderr, p.stderr
        assert b'madrip config set output.directory' in p.stderr, p.stderr
    p = run(madrip, 'rip', '--test', '-q', '-d', cue, '-m', 'none',
            '--verify', 'none', '-t', '1')
    assert b'no output directory' not in p.stderr, p.stderr


def check_watch(madrip, cue, work):
    """madrip watch: its options only where they belong; started, it says
    how it watches, and Ctrl-C stops it (where Python can send one).  No
    drive is read: --rip is tried on a disc image, which is no drive."""
    for args, said in ((['rip', '--rip'], b'--rip is for madrip watch'),
                       (['watch', '--eject'], b'--eject is for'),
                       (['watch', '--rip', '--release', '1'],
                        b'not for madrip watch --rip'),
                       (['watch', '--rip', '--track-tag', '1:TITLE=x'],
                        b'not for madrip watch --rip')):
        p = run(madrip, *args, expect=2)
        assert said in p.stderr, (args, p.stderr)
    if os.name == 'nt':
        return
    for extra in ([], ['--rip', '-d', cue, '-o', os.path.join(work, 'w')]):
        p = subprocess.Popen([madrip, 'watch', *extra],
                             stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        time.sleep(1.5)
        if p.poll() is None:
            p.send_signal(signal.SIGINT)
        try:
            out, err = p.communicate(timeout=30)
        except subprocess.TimeoutExpired:
            p.kill()
            sys.exit(f'madrip watch {extra}: Ctrl-C did not stop it')
        if p.returncode == 4:
            # No way to hear of discs on this machine: it says why.
            assert b'cannot be noticed' in err, err
            continue
        assert p.returncode == 0, (extra, p.returncode, err)
        assert b'Watching the drives (' in err, err
        assert out == b'', out


# A disc no database knows: its album in the default names, "Unknown
# Album [DISCID]", by its MusicBrainz disc ID.
DISC_IDS = {}
UA = None  # the test disc's: main() sets it


def unknown_album(madrip, cue):
    if cue not in DISC_IDS:
        out = run(madrip, 'lookup', '-m', 'none', '-d', cue).stdout.decode()
        DISC_IDS[cue] = re.search(r'MusicBrainz disc ID: (\S+)', out)[1]
    return f'Unknown Album [{DISC_IDS[cue]}]'


def files_under(directory):
    return sorted(os.path.relpath(os.path.join(d, f), directory)
                  for d, _, names in os.walk(directory) for f in names)


def read_file(*parts):
    with open(os.path.join(*parts), 'rb') as f:
        return f.read()


def write_text(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        f.write(text)


def check_config(madrip, cue, work, track_bytes):
    """The configuration file: its settings, the options over them, its
    errors, where it is, and madrip config."""
    conf = os.path.join(work, 'conf', 'madrip.conf')
    write_text(conf, """# A test's settings.
[output]
format = pcm
naming = %tracknumber% %comment%

[metadata]
providers = none

[verify]
methods = none

[replaygain]
enabled = false

[cli]
quiet = true

[tags]
COMMENT = from the config
""")
    rip = ('rip', '-d', cue, '-t', '1')

    # The tests read no configuration but their own: none of the user's
    # or the system's.
    p = run(madrip, 'config', 'path')
    own = (os.environ.get('APPDATA' if os.name == 'nt' else
                          'XDG_CONFIG_HOME', '') + '/madrip/madrip.conf')
    if p.stdout.decode().strip() != own:
        sys.exit(f'madrip would read {p.stdout.decode().strip()}, which '
                 'changes what these tests test: move it away to run them')

    # Its settings, its tags among them.
    out = os.path.join(work, 'conf-rip')
    p = run(madrip, '--config', conf, *rip, '-o', out)
    assert p.stderr == b'', p.stderr  # quiet
    name = f'Unknown Artist - {UA} (track 1).log'
    assert files_under(out) == ['01 from the config.pcm', name], \
        files_under(out)
    assert read_file(out, '01 from the config.pcm') == track_bytes(1)
    log = read_file(out, name).decode()
    assert 'ReplayGain:     off' in log, log
    assert 'Verification:   none' in log, log
    assert 'AccurateRip:    not asked' in log, log
    assert 'Release:        none' in log, log

    # The options given override it.
    out = os.path.join(work, 'conf-over')
    p = run(madrip, '--config', conf, *rip, '-o', out, '-f', 'wav',
            '-T', 'COMMENT=from the command line', '--replaygain',
            '--no-quiet')
    assert 'Track 01' in p.stderr.decode(), p.stderr
    assert files_under(out) == ['01 from the command line.wav', name], \
        files_under(out)
    assert 'ReplayGain:     2.0' in read_file(out, name).decode()

    # --no-config reads none.
    out = os.path.join(work, 'conf-none')
    run(madrip, '--config', conf, '--no-config', '-q', *rip, '-o', out,
        '-m', 'none', '--verify', 'none', '-f', 'pcm', '-n', 'x')
    assert files_under(out) == sorted(['x.pcm', name]), files_under(out)

    # A bad value stops it, saying where; an unknown key is a warning.
    bad = os.path.join(work, 'conf', 'bad.conf')
    write_text(bad, '[output]\nformat = pcm\n\n[drive]\nparanoia = most\n')
    p = run(madrip, '--config', bad, *rip, '-o', out, expect=2)
    assert f'{bad}:5: [drive] paranoia: "most" is not one of off, ' \
           'overlap, full' in p.stderr.decode(), p.stderr
    write_text(bad, '[format.pcm]\nlevel = 1\n')
    p = run(madrip, '--config', bad, *rip, '-o', out, expect=2)
    assert f'{bad}:2: [format.pcm] level:' in p.stderr.decode(), p.stderr
    write_text(bad, '[output]\ncolour = blue\n[cli]\nquiet = true\n'
                    '[metadata]\nproviders = none\n')
    p = run(madrip, '--config', bad, *rip, '-o', out, '--verify', 'none',
            '-f', 'pcm')
    assert f'warning: {bad}:2: [output] colour is not a setting' in \
        p.stderr.decode(), p.stderr
    write_text(bad, '[output\n')
    p = run(madrip, '--config', bad, 'toc', '-d', cue, expect=2)
    assert f'{bad}:1:' in p.stderr.decode(), p.stderr
    run(madrip, '--config', os.path.join(work, 'conf', 'missing.conf'),
        'toc', '-d', cue, expect=2)

    # Where it is looked for: next to madrip, the user's, the system's;
    # the first there is read.  (Next to madrip is the library test's.)
    home = os.path.join(work, 'home')
    xdg = os.path.join(home, 'xdg')
    env = dict(os.environ, XDG_CONFIG_HOME=xdg, APPDATA=xdg, HOME=home,
               USERPROFILE=home, XDG_CONFIG_DIRS=os.path.join(home, 'sys'),
               PROGRAMDATA=os.path.join(home, 'sys'))
    mine = xdg + '/madrip/madrip.conf'
    system = os.path.join(home, 'sys') + '/madrip/madrip.conf'
    music = os.path.join(home, 'Music')
    p = run(madrip, 'config', 'path', env=env)
    assert p.stdout.decode().strip() == mine, p.stdout  # none yet: yours
    # Only the system's: it is read; ~/ in a path is the home directory.
    write_text(system, '# For everyone.\n[output]\nformat = pcm\n'
                       'directory = ~/Music\nnaming = sys%tracknumber%\n'
                       '[cli]\nquiet = true\n[metadata]\nproviders = none\n'
                       '[verify]\nmethods = none\n')
    p = run(madrip, 'config', 'path', env=env)
    assert p.stdout.decode().strip() == system, p.stdout
    assert "(the system's)" in run(madrip, 'config', env=env).stdout.decode()
    run(madrip, *rip, env=env)
    assert files_under(music) == sorted(['sys01.pcm', name]), \
        files_under(music)
    # Changing it writes yours, from the system's, which stays as it was.
    p = run(madrip, 'config', 'set', 'output.naming', 'mine%tracknumber%',
            env=env)
    assert f"wrote {mine}, from the system's {system}" in \
        p.stderr.decode(), p.stderr
    assert read_file(system).decode().count('sys%tracknumber%') == 1
    assert read_file(mine).decode().startswith('# For everyone.\n[output]\n'
                                               'format = pcm\n')
    p = run(madrip, 'config', 'path', env=env)
    assert p.stdout.decode().strip() == mine, p.stdout
    # The log, "(track 1).log", is the last rip's: refused, then written
    # over.
    p = run(madrip, *rip, env=env, expect=1)
    assert f'{name} is there already' in p.stderr.decode(), p.stderr
    run(madrip, *rip, '--overwrite', env=env)
    assert 'mine01.pcm' in files_under(music), files_under(music)

    # madrip config: its changes keep the file as it was otherwise.
    edited = os.path.join(work, 'conf', 'edited.conf')
    write_text(edited, '# Mine.\n[output]\n# the formats\nformat = pcm\n')
    def config(*args, expect=0):
        return run(madrip, '--config', edited, 'config', *args,
                   expect=expect)
    config('set', 'output.format', 'flac,wav')
    config('set', 'drive.offset', '-48')  # a value like an option
    config('add', 'tags.GENRE', 'Pop')
    config('add', 'tags.GENRE', 'Dance')
    config('set', 'format.wav.x', '1', expect=2)  # wav takes no options
    config('set', 'output.format', 'ogg', expect=2)
    config('set', 'nodot', '1', expect=2)
    # A template with a function that is not one, or given the wrong
    # number of arguments, is refused, not put in file names as
    # "[UNKNOWN FUNCTION]".
    p = config('set', 'output.naming', '$nosuchfn(%title%)', expect=2)
    assert b'no function is called $nosuchfn' in p.stderr, p.stderr
    p = config('set', 'output.naming', '$left(%title%)', expect=2)
    assert b'$left takes 2 arguments, not 1' in p.stderr, p.stderr
    assert read_file(edited).decode() == (
        '# Mine.\n[output]\n# the formats\nformat = flac,wav\n\n'
        '[drive]\noffset = -48\n\n[tags]\nGENRE = Pop\nGENRE = Dance\n'), \
        read_file(edited)
    assert config('get', 'drive.offset').stdout == b'-48\n'
    config('get', 'drive.retries', expect=1)  # not set
    # A drive's own read size: from 8 to 52 sectors.
    own = 'drive.Some_Drive.max-read'
    config('set', own, '53', expect=2)
    config('set', own, '7', expect=2)
    config('set', own, '40')
    assert config('get', own).stdout == b'40\n'
    config('set', 'drive.Some_Drive.read-size', '16', expect=2)
    config('unset', own)
    assert b'max-read' not in read_file(edited)
    config('unset', 'tags.GENRE')
    assert b'GENRE' not in read_file(edited)
    listing = config().stdout.decode()  # list, the default
    for want in (f'# {edited}', 'drive.offset = -48',
                 'drive.retries = 20  (the default)',
                 'drive.device  (not set)', '    --retries: Retries of a',
                 'output.format = flac,wav'):
        assert want in listing, listing
    config('bogus', expect=2)
    config('get', expect=2)
    run(madrip, '--no-config', 'config', 'path', expect=2)


def check_silent(madrip, cue, work, track_bytes):
    """silent.cue's track 2 is digital silence: it is ripped like any
    other, so that the cue sheet describes the disc."""
    silent = os.path.join(os.path.dirname(cue), 'silent.cue')
    out = os.path.join(work, 'silent')
    run(madrip, 'rip', '-q', '-m', 'none', '--verify', 'none', '-d', silent,
        '-f', 'pcm', '-o', out, '-n', '%tracknumber%')
    name = f'Unknown Artist - {UA}'
    assert files_under(out) == ['01.pcm', '02.pcm', '03.pcm', name + '.cue',
                                name + '.log'], files_under(out)
    assert read_file(out, '02.pcm') == bytes(len(track_bytes(2)))
    assert read_file(out, '03.pcm') == track_bytes(3)
    layout = [(1, 0, 0), (2, 300, 450), (3, 1500, 1500)]
    sheet = os.path.join(out, name + '.cue')
    assert cue_layout(sheet) == layout, cue_layout(sheet)


# Whether the build heeds MADRIP_TEST_FLAKY (-Dtest-hooks=true): without
# it, the reads it would spoil are not checked.
HOOKS = os.environ.get('MADRIP_TEST_HOOKS') == '1'


def main():
    madrip, cue, bin_path, work = sys.argv[1:5]
    flac = sys.argv[5] if len(sys.argv) > 5 and sys.argv[5] else None
    metaflac = sys.argv[6] if len(sys.argv) > 6 and sys.argv[6] else None
    with open(bin_path, 'rb') as f:
        disc = f.read()
    # The test disc's album in the default names, no database knowing it.
    global UA
    UA = unknown_album(madrip, cue)

    def track_bytes(n):
        start, length = TRACKS[n]
        return disc[start * SECTOR:(start + length) * SECTOR]

    def read(*parts):
        with open(os.path.join(work, *parts), 'rb') as f:
            return f.read()

    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)

    toc = run(madrip, 'toc', '-d', cue).stdout.decode()
    assert 'MCN: 0724384960650' in toc, toc
    assert 'GBAYE2600001' in toc, toc
    assert '2200' in toc, toc
    assert 'Sessions' not in toc, toc
    # An Enhanced CD's second session.
    toc = run(madrip, 'toc', '-d',
              os.path.join(os.path.dirname(cue), 'enhanced.cue')).stdout
    assert b'Sessions: 2, the last from track 4\n' in toc, toc

    # --version: madrip's, then its libraries'.
    version = run(madrip, '--version').stdout.decode().splitlines()
    assert version[0].startswith('madrip '), version
    assert any(line.split()[:1] == ['libcdio'] for line in version[1:]), \
        version
    assert any(line.startswith('Copyright (C) ') for line in version), version

    formats = run(madrip, 'formats').stdout.decode()
    for name in ('flac', 'opus', 'mp3', 'alac', 'wavpack', 'wav', 'aiff',
                 'pcm',
                 'musicbrainz',
                 'cdtext'):
        assert name in formats, formats
    built = {line.split()[0] for line in formats.splitlines()
             if line and not line.startswith(' ') and
             '(not built)' not in line}

    # A format this build left out is refused, saying why.
    for name in ('flac', 'opus', 'mp3', 'alac', 'wavpack'):
        if name not in built:
            p = run(madrip, 'rip', '-m', 'none', '--verify', 'none', '-n', 'track%tracknumber%', '-d', cue,
                    '-f', name, '-o', os.path.join(work, 'x'), expect=2)
            assert b'built without' in p.stderr, p.stderr

    check_config(madrip, cue, work, track_bytes)
    check_no_output(madrip, cue)
    check_watch(madrip, cue, work)
    check_htoa(madrip, cue, work, disc)
    check_single_file(madrip, cue, work, disc)
    check_secure_reads(madrip, cue, work, disc, track_bytes)
    check_test_mode(madrip, cue, work)
    check_deemphasis(madrip, cue, work, track_bytes)
    check_track_tags(madrip, cue, work)
    check_verify_none(madrip, cue, work)
    check_offline(madrip, cue, work)
    check_after(madrip, cue, work)
    check_indexes(madrip, cue, work)
    check_stale_reads(madrip, cue, work)
    check_data_tracks(madrip, cue, work)
    check_silent(madrip, cue, work, track_bytes)
    check_wav_tags(madrip, cue, work, track_bytes)
    check_aiff(madrip, cue, work, track_bytes)
    if 'mp3' in built:
        check_mp3(madrip, cue, work, track_bytes)
    if 'opus' in built:
        check_opus(madrip, cue, work, track_bytes)
    if 'alac' in built:
        check_alac(madrip, cue, work, track_bytes)
    if 'wavpack' in built:
        check_wavpack(madrip, cue, work, track_bytes)
    if 'flac' not in built:
        print('FLAC is not built: skipping its checks')
        shutil.rmtree(work)
        return

    # FLAC by default, into the directory itself.
    out = os.path.join(work, 'default')
    p = run(madrip, 'rip', '-m', 'none', '--verify', 'none', '-n', 'track%tracknumber%', '-q', '-d', cue, '-t', '1', '-o', out)
    assert audio(out) == ['track01.flac'], audio(out)
    assert read('default', 'track01.flac')[:4] == b'fLaC'

    # The default names: a directory by album artist, album, year, media,
    # format and label, unknown here but for the media and format.
    out = os.path.join(work, 'named')
    run(madrip, 'rip', '-q', '-m', 'none', '--verify', 'none', '-d', cue,
        '-t', '2', '-o', out)
    assert os.path.isfile(os.path.join(
        out, f'Unknown Artist - {UA} [CD FLAC]', '02.flac')), \
        list(os.walk(out))
    run(madrip, 'rip', '-q', '-m', 'none', '--verify', 'none', '-d', cue,
        '-t', '2', '-o', out, '-T', 'ARTIST=AC/DC', '-T', 'ALBUM=Back: In',
        '-T', 'TITLE=Hells Bells?', '-T', 'DATE=1980-07-25',
        '-T', 'LABEL=Atlantic', '-T', 'CATALOGNUMBER=SD 16018')
    assert os.path.isfile(os.path.join(
        out, 'AC_DC - Back_ In (1980) [CD FLAC] {Atlantic SD 16018}',
        '02 - Hells Bells_.flac')), list(os.walk(out))
    # Each format its own directory, named by it.
    out = os.path.join(work, 'named-formats')
    run(madrip, 'rip', '-q', '-m', 'none', '--verify', 'none', '-d', cue,
        '-t', '2', '-f', 'wav,pcm', '-o', out)
    for f in (f'Unknown Artist - {UA} [CD WAV]/02.wav',
              f'Unknown Artist - {UA} [CD PCM]/02.pcm'):
        assert os.path.isfile(os.path.join(out, f)), list(os.walk(out))
    run(madrip, 'rip', '-d', cue, '-n', '$frob(', '-o', out, expect=2)
    # %codec% (and cyanrip's %format%) in the names replaces the directory
    # a format gets of its own.
    out = os.path.join(work, 'codec')
    run(madrip, 'rip', '-q', '-m', 'none', '--verify', 'none', '-d', cue,
        '-t', '2', '-f', 'wav,pcm', '-o', out,
        '-n', "'['%codec%']'/%tracknumber% [%format%]")
    for f in ('[WAV]/02 WAV.wav', '[PCM]/02 PCM.pcm'):
        assert os.path.isfile(os.path.join(out, f)), list(os.walk(out))
    # In the files' names only, it would leave the formats one directory,
    # and one cue sheet and log: each has its own directory, as without.
    out = os.path.join(work, 'codec-file')
    run(madrip, 'rip', '-q', '-m', 'none', '--verify', 'none', '-d', cue,
        '-t', '2', '-f', 'wav,pcm', '-o', out,
        '-n', 'album/%tracknumber% %format%')
    for f in ('wav/album/02 WAV.wav', 'pcm/album/02 PCM.pcm'):
        assert os.path.isfile(os.path.join(out, f)), list(os.walk(out))

    # The cue sheet describes the disc: read as players read a multi-file
    # cue sheet, it gives the tracks' starts and pregaps.
    out = os.path.join(work, 'cue')
    run(madrip, 'rip', '-q', '-m', 'cdtext', '--verify', 'none', '-d', cue,
        '-f', 'pcm', '-o', out, '-n', '%tracknumber%')
    sheet = os.path.join(out, 'The Testers - Noise Café.cue')
    with open(sheet, 'rb') as f:
        text = f.read().decode()
    assert 'FILE "01.pcm" BINARY' in text, text
    assert '    INDEX 00 00:04:00\r\nFILE "02.pcm" BINARY' in text, text
    layout = [(1, 0, 0), (2, 300, 450), (3, 1500, 1500)]
    assert cue_layout(sheet) == layout, cue_layout(sheet)

    # Tracks in directories of their own: the cue sheet, next to the first,
    # finds the others.
    out = os.path.join(work, 'apart')
    run(madrip, 'rip', '-q', '-m', 'none', '--verify', 'none', '-d', cue,
        '-f', 'pcm', '-o', out, '-n', '%tracknumber%/audio')
    with open(os.path.join(out, '01', f'Unknown Artist - {UA}.cue'),
              'rb') as f:
        text = f.read().decode()
    for want in ('FILE "audio.pcm" BINARY', 'FILE "../02/audio.pcm" BINARY',
                 'FILE "../03/audio.pcm" BINARY'):
        assert want in text, text
    sheet = os.path.join(out, '01', f'Unknown Artist - {UA}.cue')
    assert cue_layout(sheet) == layout, cue_layout(sheet)

    # Some tracks only: a log named for them (a whole rip's left be), no
    # cue sheet.
    out = os.path.join(work, 'some')
    p = run(madrip, 'rip', '-m', 'none', '--verify', 'none', '-d', cue,
            '-t', '2', '-f', 'pcm', '-o', out, '-n', '%tracknumber%')
    assert sorted(os.listdir(out)) == [
        '02.pcm', f'Unknown Artist - {UA} (track 2).log']
    run(madrip, 'rip', '-q', '-m', 'none', '--verify', 'none', '-d', cue,
        '-t', '1,3', '-f', 'pcm', '-o', out, '-n', '%tracknumber%')
    assert f'Unknown Artist - {UA} (tracks 1, 3).log' in \
        os.listdir(out), os.listdir(out)
    # Tracks ripped already: not written over, without --overwrite.
    before = read('some', '01.pcm')
    q = run(madrip, 'rip', '-q', '-m', 'none', '--verify', 'none', '-d',
            cue, '-t', '1-2', '-f', 'pcm', '-o', out, '-n', '%tracknumber%',
            expect=1)
    assert b'01.pcm is there already, and 1 more' in q.stderr, q.stderr
    assert b'--overwrite writes over them' in q.stderr, q.stderr
    assert f'Unknown Artist - {UA} (tracks 1-2).log' not in \
        os.listdir(out), os.listdir(out)
    assert read('some', '01.pcm') == before
    run(madrip, 'rip', '-q', '-m', 'none', '--verify', 'none', '-d', cue,
        '-t', '1-2', '-f', 'pcm', '-o', out, '-n', '%tracknumber%',
        '--overwrite')
    assert f'Unknown Artist - {UA} (tracks 1-2).log' in \
        os.listdir(out), os.listdir(out)
    assert b'no cue sheet' in p.stderr, p.stderr

    # Three formats at once, a directory each, with tags and ReplayGain.
    out = os.path.join(work, 'all')
    p = run(madrip, 'rip', '-m', 'none', '--verify', 'none', '-n', 'track%tracknumber%', '-d', cue, '-f', 'flac,wav,pcm', '-o', out,
            '-O', 'flac:compression-level=5', '-T', 'ARTIST=Someone',
            '-T', 'ALBUM=Noise', '--deemphasis', 'never')
    log = p.stderr.decode()
    for n in TRACKS:
        assert re.search(rf'Track 0{n}: \d+ sectors, ok', log), log
    assert len(re.findall(r'AccurateRip v1 [0-9A-F]{8}  v2 [0-9A-F]{8}  '
                          r'CRC32 [0-9A-F]{8}', log)) == 3, log
    assert 'Album: ReplayGain' in log, log
    for n in TRACKS:
        assert read('all', 'pcm', f'track0{n}.pcm') == track_bytes(n)
        wav = read('all', 'wav', f'track0{n}.wav')
        assert wav[44:] == track_bytes(n), f'track {n} WAV differs'
        assert read('all', 'flac', f'track0{n}.flac')[:4] == b'fLaC'

    # The WAV header.
    riff, size, wave, fmt = struct.unpack('<4sI4s4s', wav[:16])
    assert (riff, wave, fmt) == (b'RIFF', b'WAVE', b'fmt '), wav[:16]
    assert size == len(wav) - 8
    channels, rate = struct.unpack('<HI', wav[22:28])
    bits, = struct.unpack('<H', wav[34:36])
    assert (channels, rate, bits) == (2, 44100, 16)
    assert wav[36:40] == b'data'

    if flac:
        for n in TRACKS:
            path = os.path.join(out, 'flac', f'track0{n}.flac')
            raw = subprocess.run(
                [flac, '-s', '-d', '-c', '--force-raw-format',
                 '--endian=little', '--sign=signed', path],
                capture_output=True, check=True, env=TOOL_ENV).stdout
            assert raw == track_bytes(n), f'track {n}: flac decodes otherwise'
            # flac -t checks the MD5 in STREAMINFO.
            subprocess.run([flac, '-s', '-t', path], check=True, env=TOOL_ENV)

    if metaflac:
        path = os.path.join(out, 'flac', 'track02.flac')
        tags = subprocess.run([metaflac, '--export-tags-to=-', path],
                              capture_output=True, check=True, env=TOOL_ENV).stdout.decode()
        tags = dict(line.split('=', 1) for line in tags.splitlines())
        assert tags['TRACKNUMBER'] == '2', tags
        assert tags['TRACKTOTAL'] == '3', tags
        assert tags['ARTIST'] == 'Someone', tags
        assert tags['ALBUM'] == 'Noise', tags
        assert tags['BARCODE'] == '0724384960650', tags
        for key in ('REPLAYGAIN_TRACK_GAIN', 'REPLAYGAIN_ALBUM_GAIN'):
            assert re.fullmatch(r'-?\d+\.\d\d dB', tags[key]), tags
        for key in ('REPLAYGAIN_TRACK_PEAK', 'REPLAYGAIN_ALBUM_PEAK'):
            assert re.fullmatch(r'\d\.\d{6}', tags[key]), tags
        # Track 1 has an ISRC; track 2 does not.
        tags1 = subprocess.run(
            [metaflac, '--export-tags-to=-',
             os.path.join(out, 'flac', 'track01.flac')],
            capture_output=True, check=True, env=TOOL_ENV).stdout.decode()
        assert 'ISRC=GBAYE2600001' in tags1, tags1
        assert 'ISRC' not in tags

    # Without ReplayGain.
    out = os.path.join(work, 'norg')
    run(madrip, 'rip', '-m', 'none', '--verify', 'none', '-n', 'track%tracknumber%', '-q', '-d', cue, '-t', '3', '-o', out,
        '--no-replaygain')
    if metaflac:
        tags = subprocess.run(
            [metaflac, '--export-tags-to=-', os.path.join(out, 'track03.flac')],
            capture_output=True, check=True, env=TOOL_ENV).stdout.decode()
        assert 'REPLAYGAIN' not in tags, tags

    # Raw PCM on standard output, several tracks back to back.
    p = run(madrip, 'rip', '-m', 'none', '--verify', 'none', '--deemphasis', 'never', '-n', 'track%tracknumber%', '-q', '-d', cue, '-t', '2-3', '-f', 'pcm',
            '-o', '-')
    assert p.stdout == track_bytes(2) + track_bytes(3), 'stdout PCM differs'

    # One FLAC track on standard output.
    p = run(madrip, 'rip', '-m', 'none', '--verify', 'none', '--deemphasis', 'never', '-n', 'track%tracknumber%', '-q', '-d', cue, '-t', '2', '-o', '-')
    assert p.stdout[:4] == b'fLaC'
    if flac:
        raw = subprocess.run(
            [flac, '-s', '-d', '-c', '--force-raw-format', '--endian=little',
             '--sign=signed', '-'],
            input=p.stdout, capture_output=True, check=True, env=TOOL_ENV).stdout
        assert raw == track_bytes(2), 'stdout FLAC decodes otherwise'

    # With paranoia too.
    out = os.path.join(work, 'paranoia')
    run(madrip, 'rip', '-m', 'none', '--verify', 'none', '-n', 'track%tracknumber%', '-q', '-d', cue, '-t', '3', '-f', 'pcm', '-p', 'full',
        '-o', out)
    assert read('paranoia', 'track03.pcm') == track_bytes(3)

    # Usage errors.
    run(madrip, 'rip', '-m', 'none', '--verify', 'none', '-n', 'track%tracknumber%', '-d', cue, '-t', '4', expect=2)
    run(madrip, 'rip', '-m', 'none', '--verify', 'none', '-n', 'track%tracknumber%', '-d', cue, '-t', 'x', expect=2)
    run(madrip, 'rip', '-m', 'none', '--verify', 'none', '-n', 'track%tracknumber%', '-d', cue, '-o', '-', expect=2)  # FLAC, three tracks
    run(madrip, 'rip', '-m', 'none', '--verify', 'none', '-n', 'track%tracknumber%', '-d', cue, '-f', 'flac,wav', '-o', '-', expect=2)
    run(madrip, 'rip', '-m', 'none', '--verify', 'none', '-n', 'track%tracknumber%', '-d', cue, '-f', 'mp9', expect=2)
    run(madrip, 'rip', '-m', 'none', '--verify', 'none', '-n', 'track%tracknumber%', '-d', cue, '-f', 'flac,flac', expect=2)
    run(madrip, 'rip', '-m', 'none', '--verify', 'none', '-n', 'track%tracknumber%', '-d', cue, '-O', 'wav:level=1', expect=2)
    run(madrip, 'rip', '-m', 'none', '--verify', 'none', '-n', 'track%tracknumber%', '-d', cue, '-O', 'flac:compression-level=99',
        expect=2)
    run(madrip, 'rip', '-m', 'none', '--verify', 'none', '-n', 'track%tracknumber%', '-d', cue, '-T', 'NOEQUALS', expect=2)
    run(madrip, 'frobnicate', expect=2)
    run(madrip, 'toc', '-d', os.path.join(work, 'missing.cue'), expect=1)

    shutil.rmtree(work)


if __name__ == '__main__':
    main()
