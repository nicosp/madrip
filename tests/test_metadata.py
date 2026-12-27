#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Run test_metadata, and madrip, against a fake MusicBrainz on localhost:
test_metadata.py TEST_METADATA MADRIP DISC.cue LATIN1.cue DISC.bin DATADIR
                 WORKDIR [METAFLAC]

It also plays AccurateRip under /ar (knowing the test disc) and
/unknown-ar (knowing nothing), and the CTDB under /ctdb and /unknown-ctdb
likewise, so that no test asks the real ones.

The server answers /PATH/ws/2/discid/ID by PATH: "exact" and "toc" with
the fixtures, "unknown" 404, "busy" 503 (Retry-After: 1) and "throttled"
429 (none) once then the fixture, "slow" and "toolong" always 503
(Retry-After: 30 and 120), "error" 500, "garbage" something that is not
JSON.  It counts TCP connections, so that
the test can check the requests shared one."""

import glob
import http.server
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import threading
import time
import urllib.parse
import zlib

# Reference tools (flac, metaflac, ffmpeg) run without the test's library
# path: in a sanitizer build it points at instrumented libraries, which a
# tool linking the same ones (FFmpeg links libcdio) cannot load.
TOOL_ENV = {k: v for k, v in os.environ.items()
            if k not in ('LD_LIBRARY_PATH', 'DYLD_LIBRARY_PATH')}


def audio(directory):
    """The files of a directory, its cue sheet, log and cover aside."""
    return sorted(f for f in os.listdir(directory)
                  if not f.endswith(('.cue', '.log', '.png', '.jpg')))


def rip_at_terminal(args, answer):
    """Run madrip with standard input and error a terminal (a pty), and
    give @answer once it asks: what it wrote there."""
    import pty
    import select
    master, slave = pty.openpty()
    p = subprocess.Popen(args, stdin=slave, stderr=slave,
                         stdout=subprocess.DEVNULL)
    os.close(slave)
    seen, answered = b'', False
    while True:
        ready, _, _ = select.select([master], [], [], 30)
        if not ready:
            p.kill()
            raise AssertionError(seen.decode(errors='replace'))
        try:
            chunk = os.read(master, 4096)
        except OSError:  # the child is gone: the pty is closed
            break
        if not chunk:
            break
        seen += chunk
        if not answered and b'Which release' in seen:
            os.write(master, answer)
            answered = True
    os.close(master)
    assert p.wait() == 0, seen.decode(errors='replace')
    return seen.decode(errors='replace')


def png(width, height):
    """A small PNG, red, for the fake Cover Art Archive."""
    import zlib

    def chunk(kind, data):
        return (struct.pack('>I', len(data)) + kind + data +
                struct.pack('>I', zlib.crc32(kind + data)))
    rows = b''.join(b'\0' + b'\xff\0\0' * width for _ in range(height))
    return (b'\x89PNG\r\n\x1a\n' +
            chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2, 0,
                                       0, 0)) +
            chunk(b'IDAT', zlib.compress(rows)) + chunk(b'IEND', b''))


COVER = png(3, 2)


def flac_blocks(path):
    """The types of a FLAC file's metadata blocks."""
    with open(path, 'rb') as f:
        assert f.read(4) == b'fLaC'
        types = []
        while True:
            header = f.read(4)
            types.append(header[0] & 0x7F)
            f.seek(int.from_bytes(header[1:], 'big'), 1)
            if header[0] & 0x80:
                return types



TRACKS = [(0, 450), (450, 1050), (1500, 700)]


def dbar(disc, v1=False):
    """The test disc's AccurateRip entry, as the database would have it:
    of v2 checksums, or of v1 ones (older rippers')."""
    words = struct.unpack('<%dI' % (len(disc) // 4), disc)
    out = struct.pack('<BIII', 3, 0, 0, 0)
    for n, (start, length) in enumerate(TRACKS):
        frames = length * 588
        lo_from = 2940 if n == 0 else 1
        hi_to = frames - 2940 if n == len(TRACKS) - 1 else frames
        lo = hi = 0
        for i in range(1, frames + 1):
            if lo_from <= i <= hi_to:
                p = words[start * 588 + i - 1] * i
                lo += p & 0xFFFFFFFF
                hi += p >> 32
        c450 = sum((i + 1) * words[(start + 450) * 588 + i]
                   for i in range(588)) & 0xFFFFFFFF
        crc = lo if v1 else lo + hi
        out += struct.pack('<BII', 9, crc & 0xFFFFFFFF, c450)
    return out


def pressing(disc, shift):
    """The disc as another pressing has it: its samples @shift from this
    one's (its sample p is this one's p + shift), silence past the ends."""
    if shift >= 0:
        return disc[4 * shift:] + bytes(4 * shift)
    return bytes(-4 * shift) + disc[:4 * shift]


def ctdb(disc, toc):
    """The CTDB's answer for the TOC asked, of track CRCs as CUETools
    makes them from @disc (a bin from LSN 0): the first audio track's first
    10 sectors and the last one's last 10 + audio length % 10 left out.
    Two entries: 5 rips that agree with the disc, 2 whose track 3
    differs."""
    fields = toc.split(':')
    starts = [int(f) for f in fields[:-1]]
    leadout = int(fields[-1])
    audio = [i for i, f in enumerate(fields[:-1]) if not f.startswith('-')]
    crcs = []
    for k, i in enumerate(audio):
        first = (starts[i] + (10 if k == 0 else 0)) * 2352
        end = starts[i + 1] if i + 1 < len(starts) else leadout
        if k == len(audio) - 1:
            end -= 10 + (end - starts[0]) % 10
        crcs.append(zlib.crc32(disc[first:end * 2352]))
    other = list(crcs)
    other[2] ^= 1
    entry = ('<entry confidence="{}" crc32="00000000" id="{}" stride="5880" '
             'toc="{}" trackcrcs="{}" />')
    return ('<?xml version="1.0" encoding="utf-8"?>\n'
            '<ctdb xmlns="http://db.cuetools.net/ns/mmd-1.0#">\n ' +
            entry.format(5, 1, toc, ' '.join(f'{c:08x}' for c in crcs)) +
            '\n ' +
            entry.format(2, 2, toc, ' '.join(f'{c:08x}' for c in other)) +
            '\n</ctdb>\n')


def ctdb_mixed(disc, toc, shift):
    """ctdb()'s entries of @disc (ids 1 and 2) and of another offset's
    rips, its samples @shift from these (ids 3 and 4): one disc's rips at
    two offsets, as an entry keeps its first rip's."""
    here = ctdb(disc, toc)
    there = ctdb(pressing(disc, shift), toc)
    there = there.replace('id="1"', 'id="3"').replace('id="2"', 'id="4"')
    entries = there[there.index('<entry'):there.index('</ctdb>')]
    return here.replace('</ctdb>', entries + '</ctdb>')


def repair_entry(disc, toc, helper, work, url, shift=0, entries=None):
    """A CTDB answer with an entry of @disc's audio moved by @shift
    samples (another pressing), as CUETools submits them: its CRC and
    trackcrcs, and parity data at @url, which test_ctdbfix makes; and the
    parity file's bytes."""
    fields = toc.split(':')
    starts = [int(f) for f in fields[:-1]]
    leadout = int(fields[-1])
    disc = pressing(disc, shift)
    pcm = os.path.join(work, f'entry{shift}.pcm')
    parity = os.path.join(work, f'entry{shift}.parity')
    with open(pcm, 'wb') as f:
        f.write(disc[starts[0] * 2352:leadout * 2352])
    p = subprocess.run([helper, 'entry', pcm, parity], capture_output=True,
                       text=True, check=True)
    crc, syndrome = p.stdout.split()
    with open(parity, 'rb') as f:
        data = f.read()
    tracks = ctdb(disc, toc).split('trackcrcs="')[1].split('"')[0]
    # Each (its TOC, confidence, id): the disc's own by default.
    rows = ''.join(
        f' <entry confidence="{conf}" crc32="{crc}" hasparity="{url}" '
        f'id="{eid}" npar="8" stride="5880" syndrome="{syndrome}" '
        f'toc="{etoc}" trackcrcs="{tracks}" />\n'
        for etoc, conf, eid in (entries or [(toc, 9, 7)]))
    return ('<?xml version="1.0" encoding="utf-8"?>\n'
            '<ctdb xmlns="http://db.cuetools.net/ns/mmd-1.0#">\n' + rows +
            '</ctdb>\n'), data


def damage(disc, samples):
    """@disc with each of @samples (counted from LSN 0) changed."""
    b = bytearray(disc)
    for s in samples:
        b[4 * s] ^= 0x5A
        b[4 * s + 3] ^= 0xC3
    return bytes(b)


def mp4_meta(path):
    """An MP4 file's moov/udta/meta atom, whole; b'' if it has none."""
    with open(path, 'rb') as f:
        data = f.read()

    def children(start, end):
        p = start
        while p + 8 <= end:
            size, kind = struct.unpack('>I4s', data[p:p + 8])
            head = 8
            if size == 1:
                size, head = struct.unpack('>Q', data[p + 8:p + 16])[0], 16
            elif size == 0:
                size = end - p
            yield kind, p, p + head, p + size
            p += size

    for kind, _, body, end in children(0, len(data)):
        if kind == b'moov':
            for k2, _, b2, e2 in children(body, end):
                if k2 == b'udta':
                    for k3, at, _, e3 in children(b2, e2):
                        if k3 == b'meta':
                            return data[at:e3]
    return b''


def check_repair(madrip, cue, disc, work, base, nocaa):
    """madrip repair: rips of a damaged copy of the disc, repaired from the
    fake CTDB's parity data."""
    def run(*args, expect=0):
        p = subprocess.run([madrip, '--no-config', *args],
                           capture_output=True, text=True, encoding='utf-8')
        assert p.returncode == expect, (args, p.returncode, p.stderr)
        return p.stderr

    def rip(image, fmt, out):
        run('rip', '-q', '-d', image, '-f', fmt, '-m', 'none', *nocaa,
            '--verify', 'none', '--deemphasis', 'never', '-n',
            '%tracknumber%', '-o', out)
        return glob.glob(os.path.join(out, '*.cue'))[0]

    def image(name, data):
        d = os.path.join(work, name)
        os.makedirs(d)
        with open(cue, 'rb') as f:
            sheet = f.read()
        with open(os.path.join(d, 'disc.cue'), 'wb') as f:
            f.write(sheet)
        with open(os.path.join(d, 'disc.bin'), 'wb') as f:
            f.write(data)
        return os.path.join(d, 'disc.cue')

    def files(d, ext):
        names = sorted(n for n in os.listdir(d) if n.endswith(ext))
        out = []
        for n in names:
            with open(os.path.join(d, n), 'rb') as f:
                out.append((n, f.read()))
        return out

    # A burst of 50 samples and 100 scattered ones, in track 2.
    hurt = list(range(300000, 300050)) + [400000 + 997 * i
                                          for i in range(100)]
    bad = image('damaged', damage(disc, hurt))
    good_wav = rip(cue, 'wav', os.path.join(work, 'good-wav'))
    bad_wav = rip(bad, 'wav', os.path.join(work, 'bad-wav'))
    assert files(os.path.dirname(good_wav), '.wav') != \
        files(os.path.dirname(bad_wav), '.wav')
    server = ['--ctdb-server', f'{base}/repairctdb']

    # WAV: repaired in place in the copy, the same bytes as a good rip's.
    out = os.path.join(work, 'repaired-wav')
    err = run('repair', bad_wav, '-o', out, *server)
    assert 'Repaired from CTDB entry 7 (confidence 9 of 9, 8 syndromes a ' \
           'column): 300 words changed' in err, err
    assert 'Track 02: 150 samples repaired' in err, err
    assert 'Track 01' not in err and 'Track 03' not in err, err
    assert files(out, '.wav') == files(os.path.dirname(good_wav), '.wav')
    assert files(out, '.cue') == files(os.path.dirname(bad_wav), '.cue')
    assert files(os.path.dirname(bad_wav), '.wav') != files(out, '.wav')
    # A cue sheet, which may be anyone's, naming a file outside its own
    # directory: not written outside the one given.
    climb = os.path.join(work, 'climb', 'a', 'b')
    shutil.copytree(os.path.dirname(bad_wav), climb)
    with open(os.path.join(work, 'climb', 'evil'), 'wb') as f:
        f.write(b'evil')
    sheet = glob.glob(os.path.join(climb, '*.cue'))[0]
    with open(sheet, 'ab') as f:
        f.write(b'FILE "../../evil" BINARY\r\n')
    err = run('repair', sheet, '-o', os.path.join(work, 'climbed', 'a', 'b'),
              *server, expect=1)
    assert 'outside the cue sheet' in err, err
    assert not os.path.exists(os.path.join(work, 'climbed')), err
    # Not over what is there.
    err = run('repair', bad_wav, '-o', out, *server, expect=1)
    assert 'is there already' in err, err
    # Parity data damaged on its way: the entry's CRC says that what it
    # would make is not the disc, and nothing is written.
    out = os.path.join(work, 'repaired-bad')
    err = run('repair', bad_wav, '-o', out, '--ctdb-server',
              f'{base}/badparity', expect=3)
    assert 'too much is damaged' in err, err
    assert not os.path.exists(out), err
    # Parity data at another place than the CTDB says, from the command
    # line and from the configuration file.
    conf = os.path.join(work, 'parity.conf')
    with open(conf, 'w', encoding='utf-8') as f:
        f.write(f'[ctdb]\nserver = {base}/elsewhere/\n'
                f'parity-server = {base}/mirror/\n')
    for i, args in enumerate((
            ['--no-config', '--ctdb-server', f'{base}/elsewhere',
             '--ctdb-parity-server', f'{base}/mirror'],
            ['--config', conf])):
        out = os.path.join(work, f'repaired-mirror{i}')
        p = subprocess.run([madrip, *args, 'repair', bad_wav, '-o', out],
                           capture_output=True, text=True, encoding='utf-8')
        assert p.returncode == 0, p.stderr
        assert files(out, '.wav') == files(os.path.dirname(good_wav), '.wav')
    asked = [p for p, _, _, _ in Handler.requests if '/mirror' in p]
    assert asked == ['/mirror/parity/7'] * 2, asked
    # Not there: said, and nothing written.
    out = os.path.join(work, 'repaired-nowhere')
    err = run('repair', bad_wav, '-o', out, '--ctdb-server',
              f'{base}/elsewhere', '--ctdb-parity-server', f'{base}/nowhere',
              expect=1)
    assert '/nowhere/parity/7 answered 4' in err, err
    assert not os.path.exists(out), err
    # Compressed since, the cue sheet still naming the WAV files, as EAC's
    # does: verified and repaired all the same.
    flac = os.path.join(work, 'compressed')
    run('rip', '-q', '-d', bad, '-f', 'flac', '-m', 'none', *nocaa,
        '--verify', 'none', '--deemphasis', 'never', '-n', '%tracknumber%',
        '-o', flac)
    sheet = glob.glob(os.path.join(flac, '*.cue'))[0]
    with open(sheet, 'rb') as f:
        text = f.read()
    assert text.count(b'.flac"') == 3, text
    with open(sheet, 'wb') as f:
        f.write(text.replace(b'.flac"', b'.wav"'))
    out = os.path.join(work, 'repaired-compressed')
    err = run('repair', sheet, '-o', out, *server)
    assert '300 words changed' in err, err
    assert len(glob.glob(os.path.join(out, '*.flac'))) == 3, err
    err = run('repair', glob.glob(os.path.join(out, '*.cue'))[0], '-o',
              os.path.join(work, 'repaired-twice'), *server)
    assert 'Nothing to repair' in err, err
    # Other programs' ways: a sheet in UTF-16, an Enhanced CD's data track
    # as EAC writes one it does not read, an ID3v2 tag before a FLAC file.
    with open(sheet, 'rb') as f:
        text = f.read()
    odd = os.path.join(work, 'odd')
    shutil.copytree(flac, odd)
    odd_sheet = os.path.join(odd, os.path.basename(sheet))
    with open(os.path.join(odd, '01.flac'), 'rb') as f:
        first = f.read()
    with open(os.path.join(odd, '01.flac'), 'wb') as f:
        f.write(b'ID3\x03\x00\x00\x00\x00\x01\x00' + bytes(128) + first)
    for encoding, mark in ('utf-16-le', b'\xff\xfe'), ('utf-16-be',
                                                      b'\xfe\xff'):
        with open(odd_sheet, 'wb') as f:
            f.write(mark + (text.decode('utf-8').rstrip() +
                            '\r\n  TITLE "\U0001F3B5 Ωδή"\r\n'
                            '  TRACK 04 MODEx/2xxx\r\n'
                            '    INDEX 00 00:05:00\r\n').encode(encoding))
        err = run('verify', odd_sheet, '--verify', 'none')
        assert 'Track 03: ' in err and 'Track 04' not in err, err
    err = run('repair', odd_sheet, '-o', os.path.join(work, 'repaired-odd'),
              *server)
    assert '300 words changed' in err, err

    # Renamed since: by their track numbers, whatever comes before them in
    # every name, if they are as many as the cue sheet's.
    def check(expect=0):
        return run('verify', sheet, '--verify', 'none', expect=expect)

    assert 'track number' not in check()
    now = ['01.flac', '02.flac', '03.flac']
    for names in (['01 - Ένα.flac', '02 - 99 Things.flac', '03 - 1.flac'],
                  ['9 a.flac', '10 b.flac', '11 c.flac'],  # on from disc 1
                  ['Me - 1-1 a.flac', 'Me - 1-2 b.flac', 'Me - 1-3 c.flac']):
        for old, new in zip(now, names):
            os.rename(os.path.join(flac, old), os.path.join(flac, new))
        now = names
        err = check()
        assert '3 not there by the cue sheet\'s names: taken by their ' \
               'track numbers' in err, err
    out = os.path.join(work, 'repaired-renamed')
    err = run('repair', sheet, '-o', out, *server)
    assert '300 words changed' in err and 'track numbers' in err, err
    # Two discs' files in one directory: the sheet's, by its disc number or
    # its name.
    both = os.path.join(work, 'both')
    os.makedirs(both)
    for name, letter in zip(names, 'abc'):
        shutil.copy(os.path.join(flac, name),
                    os.path.join(both, f'2.0{"abc".index(letter) + 1}. {letter}.flac'))
        with open(os.path.join(both, f'1.0{"abc".index(letter) + 1}. x.flac'),
                  'wb') as f:
            f.write(b'not this one')
    for name, rem in ('Both (Disc 2).cue', b''), ('CD2.cue', b''), \
            ('Album.cue', b'REM DISCNUMBER 2\r\n'):
        with open(os.path.join(both, name), 'wb') as f:
            f.write(rem + text)
        err = run('verify', os.path.join(both, name), '--verify', 'none')
        assert '2.03. c.flac' in err and 'track numbers' in err, err
    for name in 'Album.cue', 'Discus 2.cue', 'Both (Disc 3).cue':
        with open(os.path.join(both, name), 'wb') as f:
            f.write(text)
        err = run('verify', os.path.join(both, name), '--verify', 'none',
                  expect=1)
        assert '01.wav: cannot open' in err, err
    # One too many, one number twice, one without: not guessed at.
    extra = os.path.join(flac, 'Me - 1-4 d.flac')
    shutil.copy(os.path.join(flac, names[0]), extra)
    assert '01.wav: cannot open' in check(expect=1)
    os.remove(os.path.join(flac, names[1]))
    assert '01.wav: cannot open' in check(expect=1)
    os.rename(extra, os.path.join(flac, 'Me - 1-3 d.flac'))
    assert '01.wav: cannot open' in check(expect=1)
    os.rename(os.path.join(flac, 'Me - 1-3 d.flac'),
              os.path.join(flac, 'Me - b.flac'))
    assert '01.wav: cannot open' in check(expect=1)
    # Another pressing's entry, 77 samples off: the same repair.
    out = os.path.join(work, 'repaired-shift')
    err = run('repair', bad_wav, '-o', out, '--ctdb-server',
              f'{base}/shiftrepair')
    assert 'its audio -77 samples apart: 300 words changed' in err, err
    assert files(out, '.wav') == files(os.path.dirname(good_wav), '.wav')
    # The same way round as madrip verify says it.
    checked = subprocess.run([madrip, '--no-config', 'verify', good_wav,
                              '--ctdb-server', f'{base}/shiftrepair',
                              '--verify', 'ctdb'],
                             capture_output=True, text=True, encoding='utf-8')
    assert 'at -77 samples' in checked.stdout + checked.stderr, (
        checked.stdout, checked.stderr)
    # The fuzzy lookup's: none of the disc's own TOC, one of another
    # length (passed over though more confident), and one of other track
    # boundaries but the same audio, which repairs it.
    out = os.path.join(work, 'repaired-fuzzy')
    err = run('repair', bad_wav, '-o', out, '--ctdb-server',
              f'{base}/fuzzyrepair')
    assert 'Repaired from CTDB entry 8 (confidence 3, an entry of another ' \
           'TOC with this audio, 8 syndromes a column): 300 words ' \
           'changed' in err, err
    assert files(out, '.wav') == files(os.path.dirname(good_wav), '.wav')
    asked = [urllib.parse.parse_qs(q)['fuzzy'] for p, q, _, _ in
             Handler.requests if p == '/fuzzyrepair/lookup2.php']
    assert asked == [['1']], asked  # repair asks for other TOCs too

    # FLAC: decoded, repaired and encoded again, tags kept; the CTDB's
    # track CRCs, of the good disc, then vouch for every track.
    bad_flac = rip(bad, 'flac', os.path.join(work, 'bad-flac'))
    out = os.path.join(work, 'repaired-flac')
    err = run('repair', bad_flac, '-o', out, *server)
    assert 'Track 02: 150 samples repaired' in err, err
    repaired = glob.glob(os.path.join(out, '*.cue'))[0]
    err = run('verify', repaired, '--verify', 'ctdb', *server)
    assert err.count('Verified by the CTDB') == 3, err
    for n, _ in files(out, '.flac'):
        assert 4 in flac_blocks(os.path.join(out, n)), n  # VORBIS_COMMENT
    err = run('verify', bad_flac, '--verify', 'ctdb', *server, expect=3)
    assert err.count('Verified by the CTDB') == 2, err

    # One FLAC file that begins before track 1's INDEX 01, whose samples
    # are not the CTDB's: the repairs are where they should be all the same.
    before = 32
    d = os.path.join(work, 'start')
    os.makedirs(d)
    with open(os.path.join(d, 'disc.bin'), 'wb') as f:
        f.write(bytes(before * 2352) + damage(disc, hurt))
    with open(os.path.join(d, 'disc.cue'), 'w') as f:
        f.write('FILE "disc.bin" BINARY\n  TRACK 01 AUDIO\n'
                '    INDEX 00 00:00:00\n    INDEX 01 00:00:32\n'
                '  TRACK 02 AUDIO\n    INDEX 01 00:06:32\n'
                '  TRACK 03 AUDIO\n    INDEX 01 00:20:32\n')
    run('rip', '-q', '-d', os.path.join(d, 'disc.cue'), '-f', 'flac',
        '--single-file', '-m', 'none', *nocaa, '--verify', 'none', '-o',
        os.path.join(d, 'rip'))
    sheet = glob.glob(os.path.join(d, 'rip', '**', '*.cue'),
                      recursive=True)[0]
    err = run('repair', sheet, '-o', os.path.join(d, 'repaired'),
              '--ctdb-server', f'{base}/startrepair')
    assert 'Track 02: 150 samples repaired' in err, err

    # WavPack, where built: encoded again as it was, its APEv2 tag (all of
    # what follows the audio) copied byte for byte; wvunpack's checks
    # passed.
    wavpack = [line for line in subprocess.run(
        [madrip, 'formats'], capture_output=True).stdout.splitlines()
        if line.startswith(b'wavpack ')]
    if wavpack and b'(not built)' not in wavpack[0]:
        bad_wv = rip(bad, 'wavpack', os.path.join(work, 'bad-wavpack'))
        out = os.path.join(work, 'repaired-wavpack')
        err = run('repair', bad_wv, '-o', out, *server)
        assert 'Track 02: 150 samples repaired' in err, err
        repaired = glob.glob(os.path.join(out, '*.cue'))[0]
        err = run('verify', repaired, '--verify', 'ctdb', *server)
        assert err.count('Verified by the CTDB') == 3, err
        wvunpack = shutil.which('wvunpack')
        for n, data in files(out, '.wv'):
            with open(os.path.join(os.path.dirname(bad_wv), n), 'rb') as f:
                before = f.read()
            at = before.rindex(b'APETAGEX', 0, len(before) - 32)
            assert data.endswith(before[at:]), n
            if wvunpack:
                p = subprocess.run([wvunpack, '-q', '-v',
                                    os.path.join(out, n)],
                                   capture_output=True, env=TOOL_ENV)
                assert p.returncode == 0, (n, p.stderr)

    # AIFF: patched in place, as WAV is, its samples big-endian.
    bad_aiff = rip(bad, 'aiff', os.path.join(work, 'bad-aiff'))
    out = os.path.join(work, 'repaired-aiff')
    err = run('repair', bad_aiff, '-o', out, *server)
    assert 'Track 02: 150 samples repaired' in err, err
    repaired = glob.glob(os.path.join(out, '*.cue'))[0]
    err = run('verify', repaired, '--verify', 'ctdb', *server)
    assert err.count('Verified by the CTDB') == 3, err
    for n, data in files(out, '.aiff'):
        with open(os.path.join(os.path.dirname(bad_aiff), n), 'rb') as f:
            before = f.read()
        assert len(data) == len(before) and data[:54] == before[:54], n

    # ALAC: the same, its tags (moov's meta) copied over byte for byte;
    # its audio, as Apple's afconvert (on macOS) or FFmpeg decodes it, a
    # good rip's.
    bad_alac = rip(bad, 'alac', os.path.join(work, 'bad-alac'))
    out = os.path.join(work, 'repaired-alac')
    err = run('repair', bad_alac, '-o', out, *server)
    assert 'Track 02: 150 samples repaired' in err, err
    repaired = glob.glob(os.path.join(out, '*.cue'))[0]
    err = run('verify', repaired, '--verify', 'ctdb', *server)
    assert err.count('Verified by the CTDB') == 3, err
    good = dict(files(os.path.dirname(good_wav), '.wav'))
    afconvert, ffmpeg = shutil.which('afconvert'), shutil.which('ffmpeg')
    for n, _ in files(out, '.m4a'):
        path = os.path.join(out, n)
        if afconvert or ffmpeg:
            wav = path + '.wav'
            subprocess.run(['afconvert', '-f', 'WAVE', '-d', 'LEI16', path,
                            wav] if afconvert else
                           [ffmpeg, '-v', 'error', '-i', path, '-map', '0:a',
                            '-c:a', 'pcm_s16le', wav], check=True,
                           env=TOOL_ENV)
            with open(wav, 'rb') as f:
                pcm = f.read()
            want = good[n[:-4] + '.wav']
            assert pcm[pcm.index(b'data') + 8:] == \
                want[want.index(b'data') + 8:], n
        assert mp4_meta(path) == \
            mp4_meta(os.path.join(os.path.dirname(bad_alac), n)), n
        assert mp4_meta(path), n  # it had tags to copy

    # Nothing to repair in a good rip: nothing written.
    out = os.path.join(work, 'repaired-good')
    err = run('repair', good_wav, '-o', out, *server)
    assert "Nothing to repair: the rip is CTDB entry 7's" in err, err
    assert not os.path.exists(out)
    # What cannot be repaired.
    err = run('repair', bad_wav, '-o', out, '--ctdb-server',
              f'{base}/unknown-ctdb', expect=4)
    assert 'Cannot repair: the CTDB does not know the disc' in err, err
    err = run('repair', bad_wav, '-o', out, '--ctdb-server', f'{base}/ctdb',
              expect=4)
    assert 'no parity data' in err, err
    # Ten sectors and more in a row: five symbols of every column.
    worse = image('worse', damage(disc, range(600000, 630000)))
    worse_wav = rip(worse, 'wav', os.path.join(work, 'worse-wav'))
    err = run('repair', worse_wav, '-o', out, *server, expect=3)
    assert 'too much is damaged' in err, err
    assert not os.path.exists(out) or not os.listdir(out)
    # A track written de-emphasised (track 2, pre-emphasised, with
    # the default --deemphasis auto): not the disc's audio, so the rip
    # cannot be repaired as it is, and the CTDB is not asked.
    deemph = os.path.join(work, 'deemph-wav')
    run('rip', '-q', '-d', bad, '-f', 'wav', '-m', 'none', *nocaa,
        '--verify', 'none', '-n', '%tracknumber%', '-o', deemph)
    deemph = glob.glob(os.path.join(deemph, '*.cue'))[0]
    err = run('repair', deemph, '-o', out, '--ctdb-server',
              f'{base}/no-such-server', expect=4)
    assert 'Cannot repair: track 2 was written de-emphasised' in err, err
    # It needs -o.
    err = run('repair', bad_wav, *server, expect=2)
    assert '-o DIR' in err, err

    # As a rip ends: the CTDB contradicts track 2 of the damaged disc,
    # and has parity data; it is repaired, its files written over, and
    # verified, the log saying so.  FLAC and WAV at once, and the disc's
    # one file.
    def rip_repaired(fmt, out, *more, expect=0):
        return run('rip', '-d', bad, '-f', fmt, '-m', 'none', *nocaa,
                   '--verify', 'ctdb', '--ctdb-server', f'{base}/elsewhere',
                   '--ctdb-parity-server', f'{base}/mirror',
                   '--deemphasis', 'never',
                   '-n', '%tracknumber%', '-o', out, *more, expect=expect)

    good = {n: b for n, b in files(os.path.dirname(good_wav), '.wav')}
    out = os.path.join(work, 'rip-repaired')
    err = rip_repaired('wav,flac', out)
    assert 'track 2: 150 samples repaired from the CTDB' in err, err
    assert 'Repaired: 1 track from the CTDB' in err, err
    assert {n: b for n, b in files(os.path.join(out, 'wav'), '.wav')} == \
        good
    assert not os.path.exists(os.path.join(out, 'wav', '.madrip-repair'))
    for fmt in ('wav', 'flac'):
        sheet = glob.glob(os.path.join(out, fmt, '*.cue'))[0]
        log = open(sheet[:-4] + '.log', encoding='utf-8').read()
        assert 'Repair:         from the CTDB\'s parity data, entry 7' \
            in log, log
        assert log.count('  Repaired:     150 samples') == 1, log
        assert log.count('  Verified:     by the CTDB') == 3, log
        # The log is the files': madrip verify agrees, CRC32s and all.
        verr = run('verify', sheet, '--verify', 'ctdb', *server)
        assert 'Verified: 3 of 3' in verr, verr
        run('check-log', sheet[:-4] + '.log')
    out = os.path.join(work, 'rip-repaired-one')
    rip_repaired('wav', out, '--single-file')
    one = glob.glob(os.path.join(out, '*.wav'))
    with open(one[0], 'rb') as f:
        data = f.read()
    whole = b''.join(b[b.index(b'data') + 8:] for _, b in sorted(good.items()))
    assert data[data.index(b'data') + 8:] == whole
    # Not asked; or a lossy format among them: left as read, said so.
    out = os.path.join(work, 'rip-unrepaired')
    err = rip_repaired('wav', out, '--no-repair', expect=3)
    assert 'repaired' not in err, err
    out = os.path.join(work, 'rip-lossy')
    err = rip_repaired('wav,mp3', out, expect=3)
    assert 'is not all lossless, so it is not repaired' in err, err


GAPS = [(440, 450), (1490, 1500), (2192, 2200)]  # sectors no file holds


def gap_disc(disc):
    """@disc with silence where GAPS are."""
    b = bytearray(disc[:2200 * 2352])
    for a, z in GAPS:
        b[a * 2352:z * 2352] = bytes((z - a) * 2352)
    return bytes(b)


def check_gaps(madrip, disc, work, base):
    """PREGAPs and POSTGAPs within a file and at its end: silence the file
    does not hold, verified and repaired around."""
    def run(*args, expect=0):
        p = subprocess.run([madrip, '--no-config', *args],
                           capture_output=True, text=True, encoding='utf-8')
        assert p.returncode == expect, (args, p.returncode, p.stderr)
        return p.stderr

    def held(data):
        """What of the disc the file holds."""
        return data[:440 * 2352] + data[450 * 2352:1490 * 2352] + \
            data[1500 * 2352:2192 * 2352]

    def msf(n):
        return f'{n // 4500:02}:{n // 75 % 60:02}:{n % 75:02}'

    def sheet(name, file, kind, data=None):
        d = os.path.join(work, name)
        os.makedirs(d, exist_ok=True)
        if data is not None:
            with open(os.path.join(d, file), 'wb') as f:
                f.write(data)
        path = os.path.join(d, 'disc.cue')
        with open(path, 'w', encoding='utf-8') as f:
            f.write(f'FILE "{file}" {kind}\n'
                    '  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n'
                    '    POSTGAP 00:00:04\n'
                    '  TRACK 02 AUDIO\n    PREGAP 00:00:06\n'
                    f'    INDEX 01 {msf(440)}\n'
                    '  TRACK 03 AUDIO\n    PREGAP 00:00:10\n'
                    f'    INDEX 01 {msf(1480)}\n    POSTGAP 00:00:08\n')
        return path

    good = gap_disc(disc)
    server = ['--ctdb-server', f'{base}/gaprepair']
    cue = sheet('good', 'disc.bin', 'BINARY', held(good))
    err = run('verify', cue, '--verify', 'ctdb', *server)
    assert err.count('Verified by the CTDB') == 3, err

    # Tracks that go back, or begin past their file's end: refused, not
    # some of them checked and the rest left out.
    def order(*starts):
        path = os.path.join(work, 'good', 'order.cue')
        with open(path, 'w', encoding='utf-8') as f:
            f.write('FILE "disc.bin" BINARY\n')
            for i, start in enumerate(starts, 1):
                f.write(f'  TRACK {i:02} AUDIO\n    INDEX 01 {msf(start)}\n')
        return path

    out = os.path.join(work, 'repaired-order')
    for starts, message in ((0, 900, 450, 1500), 'line 7: not a cue sheet'), \
            ((0, 450, 90000), 'the files end before track 3 does'):
        cue = order(*starts)
        err = run('verify', cue, '--verify', 'none', expect=1)
        assert message in err, err
        err = run('repair', cue, '-o', out, *server, expect=1)
        assert message in err, err
        assert not os.path.exists(out), err

    # Damaged in each track, on both sides of the silence.
    hurt = [440 * 588 - 1, 450 * 588, 450 * 588 + 1, 300000, 1490 * 588 - 1,
            1500 * 588, 1000000, 2192 * 588 - 6000]
    bad = damage(good, hurt)
    cue = sheet('bad', 'disc.bin', 'BINARY', held(bad))
    run('verify', cue, '--verify', 'ctdb', *server, expect=3)
    out = os.path.join(work, 'repaired')
    err = run('repair', cue, '-o', out, *server)
    assert '16 words changed' in err, err
    for track, n in (1, 1), (2, 4), (3, 3):
        assert re.search(f'Track 0{track}: {n} samples? repaired', err), err
    with open(os.path.join(out, 'disc.bin'), 'rb') as f:
        assert f.read() == held(good)

    # Encoded again: FLAC.
    if shutil.which('flac'):
        cue = sheet('bad-flac', 'disc.flac', 'WAVE')
        raw = ['--force-raw-format', '--endian=little', '--sign=signed']
        subprocess.run(['flac', '-s', *raw, '--channels=2', '--bps=16',
                        '--sample-rate=44100', '-o',
                        os.path.join(work, 'bad-flac', 'disc.flac'),
                        os.path.join(work, 'bad', 'disc.bin')],
                       check=True, env=TOOL_ENV)
        out = os.path.join(work, 'repaired-flac')
        err = run('repair', cue, '-o', out, *server)
        assert '16 words changed' in err, err
        p = subprocess.run(['flac', '-s', '-d', '-c', *raw,
                            os.path.join(out, 'disc.flac')], check=True,
                           capture_output=True, env=TOOL_ENV)
        assert p.stdout == held(good)

    # An entry with sound where the sheet has silence: no file to repair it
    # in, so what is read back is not the entry's, and nothing is written.
    cue = sheet('good', 'disc.bin', 'BINARY', held(good))
    out = os.path.join(work, 'repaired-noise')
    err = run('repair', cue, '-o', out, '--ctdb-server', f'{base}/gapnoise',
              expect=1)
    assert "is not the entry's" in err, err
    assert not os.path.exists(os.path.join(out, 'disc.bin')), err


def check_verify(madrip, cue, work, name, servers, nocaa):
    """madrip verify: the rip's files, by its cue sheet and log, against
    the fake AccurateRip and CTDB."""
    def verify(*args, expect=0):
        p = subprocess.run([madrip, '--no-config', 'verify', '-q', *servers,
                            *args], capture_output=True, text=True,
                           encoding='utf-8')
        assert p.returncode == expect, (args, p.returncode, p.stderr)
        return p.stderr

    # The FLAC rip: track 2 de-emphasised, so not checked; the others
    # accurate, their CRC32s the log's.
    out = verify(os.path.join(work, name + '.cue'))
    assert "from the log, " in out, out
    assert out.count(', as the log\'s') == 2, out
    assert 'De-emphasised when written' in out, out
    assert out.count('Verified by AccurateRip') == 2, out
    assert 'Verified: 2 of 2 tracks (1 de-emphasised, not checked)' in out, \
        out

    # A WAV rip kept as read: all three; by the CTDB if it comes first.
    wavs = work + '-verify'
    p = subprocess.run([madrip, '--no-config', 'rip', '-q', '-d', cue,
                        '-o', wavs, '-f', 'wav', '-m', 'cdtext', *servers,
                        *nocaa, '--deemphasis', 'never', '-n',
                        '%tracknumber%'],
                       capture_output=True, text=True, encoding='utf-8')
    assert p.returncode == 0, p.stderr
    sheet = next(os.path.join(wavs, f) for f in os.listdir(wavs)
                 if f.endswith('.cue'))
    out = verify(sheet)
    assert out.count('Verified by AccurateRip') == 3, out
    out = verify('--verify', 'ctdb', sheet)
    assert out.count('Verified by the CTDB') == 3, out
    assert 'AccurateRip: not asked' in out, out
    # Another pressing's rips alone: matched shifted.
    base = servers[1][:-len('/ar')]
    out = verify('--accuraterip-server', base + '/shiftar', '--verify',
                 'accuraterip', sheet)
    assert out.count("Verified by AccurateRip, by another pressing's rips "
                     "(9 of 9), +123 samples apart") == 3, out
    # The CTDB's rips at another offset are counted, as CUETools does: an
    # entry keeps its first rip's offset, so it is no other pressing.
    out = verify('--ctdb-server', base + '/shiftctdb', '--verify', 'ctdb',
                 sheet)
    assert out.count('Verified by the CTDB\n') == 3, out
    assert 'another pressing' not in out, out
    assert out.count('CTDB: accurate, confidence 7 of 7 (0 at this '
                     'offset, 7 at -77 samples)') == 2, out
    assert ('CTDB: accurate, confidence 5 of 7 (0 at this offset, 5 at -77 '
            'samples)') in out, out
    # Rips at both offsets: each entry counted, as matched either way.
    out = verify('--ctdb-server', base + '/mixedctdb', '--verify', 'ctdb',
                 sheet)
    assert out.count('Verified by the CTDB\n') == 3, out
    assert out.count('CTDB: accurate, confidence 14 of 14 (7 at this '
                     'offset, 7 at -77 samples)') == 2, out
    assert ('CTDB: accurate, confidence 10 of 14 (5 at this offset, 5 at '
            '-77 samples)') in out, out
    # AccurateRip's rips of another pressing by v2 alone, as newer rippers
    # submit them: no v1 to slide, but matched by v2 at the shift the
    # CTDB's rips matched at (a CD-R written with another offset, say).
    out = verify('--accuraterip-server', base + '/shiftar2', '--ctdb-server',
                 base + '/shiftctdb2', '--verify', 'accuraterip,ctdb', sheet)
    assert out.count("Verified by AccurateRip, by another pressing's rips "
                     "(9 of 9), +123 samples apart") == 3, out
    # Without the CTDB: at the shift AccurateRip's own checksums of sector
    # 450 give, for the tracks that have one; track 1, of 450 sectors,
    # has none, and is contradicted.
    out = verify('--accuraterip-server', base + '/shiftar2', '--verify',
                 'accuraterip', sheet, expect=3)
    assert out.count("Verified by AccurateRip, by another pressing's rips "
                     "(9 of 9), +123 samples apart") == 2, out
    assert re.search(r'Track 01:.*\n.*\n +AccurateRip: no match among 9 '
                     r'rips\n +Not verified', out), out
    # Without the log: the TOC from the cue sheet, the same disc.
    log = sheet[:-4] + '.log'
    os.rename(log, log + '.away')
    out = verify(sheet)
    assert 'from the cue sheet, without a log' in out, out
    assert out.count('Verified by AccurateRip') == 3, out
    out = verify('--log', log + '.away', sheet)
    assert out.count(', as the log\'s') == 3, out
    # Another ripper's log beside it: left out, the cue sheet's TOC; given
    # with --log, refused.
    with open(log, 'w', encoding='utf-8') as f:
        f.write('cyanrip 0.9.3 (release)\nOffset:         +48 samples\n')
    out = verify(sheet)
    assert "the log beside it is another ripper's, left out" in out, out
    assert out.count('Verified by AccurateRip') == 3, out
    assert "not one of madrip's logs" in verify('--log', log, sheet,
                                                 expect=1)
    os.replace(log + '.away', log)

    # A sample changed in track 3: neither database vouches for it, and
    # its CRC32 is not the log's.
    track3 = os.path.join(wavs, '03.wav')
    with open(track3, 'r+b') as f:
        f.seek(44 + 4 * 1000)
        f.write(b'\x01\x02')
    out = verify(sheet, expect=3)
    assert "NOT the log's" in out and 'the file has changed' in out, out
    assert 'AccurateRip: no match among 9 rips' in out, out
    assert 'CTDB: no match among 7 rips' in out, out
    assert 'Verified: 2 of 3 tracks' in out, out
    # Only the log: --verify none still finds the change.
    out = verify('--verify', 'none', sheet, expect=3)
    assert 'Verified:' not in out, out

    # What cannot be verified: a lossy file, a cue sheet with no tracks.
    bad = os.path.join(wavs, 'bad.cue')
    with open(os.path.join(wavs, 'x.mp3'), 'wb') as f:
        f.write(b'ID3\x04' + bytes(100))
    with open(bad, 'w', encoding='utf-8') as f:
        f.write('FILE "x.mp3" MP3\n  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n')
    assert 'lossy' in verify('--log', log, bad, expect=1)
    with open(bad, 'w', encoding='utf-8') as f:
        f.write('REM nothing\n')
    assert 'not a cue sheet madrip can read' in verify(bad, expect=1)
    p = subprocess.run([madrip, '--no-config', 'verify'],
                       capture_output=True, text=True)
    assert p.returncode == 2, p.stderr


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'  # keep-alive
    connections = 0
    requests = []
    busy_seen = set()  # the kinds that have been busy once
    data = None

    def setup(self):
        type(self).connections += 1
        super().setup()

    def log_message(self, *args):
        pass

    def reply(self, status, body, content_type='application/json',
              headers=()):
        body = body.encode() if isinstance(body, str) else body
        self.send_response(status)
        for name, value in headers:
            self.send_header(name, value)
        self.send_header('Content-Type', content_type)
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        url = urllib.parse.urlsplit(self.path)
        type(self).requests.append((url.path, url.query,
                                    self.headers.get('User-Agent'),
                                    self.headers.get('Accept')))
        parts = url.path.strip('/').split('/')
        if parts[:2] == ['ar', 'accuraterip']:
            if parts[-1] == 'DriveOffsets.bin':
                record = struct.pack('<h', 48) + \
                    b'Optiarc  - DVD RW AD-7740H'.ljust(33, b'\0') + \
                    struct.pack('<I', 255)
                return self.reply(200, record.ljust(69, b'\0') * 2,
                                  'application/octet-stream')
            if parts[-1].startswith('dBAR-003-'):
                return self.reply(200, self.data['dbar'],
                                  'application/octet-stream')
            return self.reply(404, 'not found', 'text/plain')
        if parts == ['ctdb', 'lookup2.php']:
            q = urllib.parse.parse_qs(url.query)
            return self.reply(200, ctdb(self.data['bin'], q['toc'][0]),
                              'application/xml')
        if parts[0] in ('repairctdb', 'shiftrepair', 'fuzzyrepair',
                        'startrepair', 'badparity', 'gaprepair',
                        'gapnoise', 'elsewhere') and \
                parts[1] == 'lookup2.php':
            xml = self.data[parts[0]][0]
            return self.reply(200, xml, 'application/xml')
        if parts[0] in ('repairctdb', 'shiftrepair', 'fuzzyrepair',
                        'startrepair', 'badparity', 'gaprepair',
                        'gapnoise', 'elsewhere') and \
                parts[1] == 'parity':
            return self.reply(200, self.data[parts[0]][1],
                              'application/octet-stream')
        if parts[0] == 'mirror':
            return self.reply(200, self.data['repairctdb'][1],
                              'application/octet-stream')
        # Text that is not UTF-8, and that a terminal or a log would obey;
        # and far more releases than there are.
        if parts == ['badtext', 'lookup2.php']:
            return self.reply(
                200, b'<ctdb><metadata source="discogs" relevance="100" '
                b'album="Bad\xff\xfeAlbum&#27;]0;X&#7;&#13;&#10;FAKE LINE'
                b'\xc2\x9b" artist="A&#x9b;B"><track name="O&#27;[2Jne"/>'
                b'<track name="Two"/><track name="Three"/></metadata></ctdb>',
                'application/xml')
        if parts == ['many', 'lookup2.php']:
            return self.reply(200, '<ctdb>' + ''.join(
                f'<metadata source="freedb" album="{i}"/>'
                for i in range(100000)) + '</ctdb>', 'application/xml')
        # The CTDB's metadata, as it answers an extensive search.
        if parts == ['ctdbmeta', 'lookup2.php']:
            q = urllib.parse.parse_qs(url.query)
            if q.get('metadata') != ['extensive'] or q.get('ctdb') != ['0']:
                return self.reply(400, 'bad request', 'text/plain')
            return self.reply(200, self.data['ctdbmeta'], 'application/xml')
        if parts == ['unknown-ctdb', 'lookup2.php']:
            return self.reply(404, 'Not Found', 'text/plain')
        if parts[:2] == ['shiftar', 'accuraterip']:
            # Only another pressing's rips, by v1 checksums.
            if parts[-1].startswith('dBAR-003-'):
                other = pressing(self.data['bin'], 123)
                return self.reply(200, dbar(other, v1=True),
                                  'application/octet-stream')
            return self.reply(404, 'not found', 'text/plain')
        if parts[:2] == ['shiftar2', 'accuraterip']:
            # Only another pressing's rips, by v2 checksums, which do not
            # slide: matched at the CTDB's shift (/shiftctdb2's) alone.
            if parts[-1].startswith('dBAR-003-'):
                other = pressing(self.data['bin'], 123)
                return self.reply(200, dbar(other),
                                  'application/octet-stream')
            return self.reply(404, 'not found', 'text/plain')
        if parts == ['shiftctdb2', 'lookup2.php']:
            q = urllib.parse.parse_qs(url.query)
            other = pressing(self.data['bin'], 123)
            return self.reply(200, ctdb(other, q['toc'][0]),
                              'application/xml')
        if parts == ['shiftctdb', 'lookup2.php']:
            q = urllib.parse.parse_qs(url.query)
            other = pressing(self.data['bin'], -77)
            return self.reply(200, ctdb(other, q['toc'][0]),
                              'application/xml')
        if parts == ['mixedctdb', 'lookup2.php']:
            q = urllib.parse.parse_qs(url.query)
            return self.reply(200, ctdb_mixed(self.data['bin'], q['toc'][0],
                                              -77),
                              'application/xml')
        if parts[:2] == ['badar', 'accuraterip']:
            # Knows the disc, with every sample of it otherwise.
            if parts[-1].startswith('dBAR-003-'):
                other = bytes(b ^ 1 for b in self.data['bin'])
                return self.reply(200, dbar(other),
                                  'application/octet-stream')
            return self.reply(404, 'not found', 'text/plain')
        if parts[:2] == ['unknown-ar', 'accuraterip']:
            return self.reply(404, 'not found', 'text/plain')
        # The Cover Art Archive: /caa has every release's, /nocaa none.
        # A Cover Art Archive that hangs up on the first requests, two or
        # all of them.
        if parts[0] in ('flakycaa', 'deadcaa') and \
                parts[1:2] == ['release']:
            asked = sum(r[0] == url.path for r in self.requests)
            if parts[0] == 'deadcaa' or asked <= 2:
                self.close_connection = True
                return None
            return self.reply(200, COVER, 'image/png')
        if parts[:1] == ['caa'] and parts[1:2] == ['release']:
            return self.reply(200, COVER, 'image/png')
        if parts[:1] == ['nocaa']:
            return self.reply(404, 'not found', 'text/plain')
        # A search: the disc ID unknown; releases found by artist and
        # title, one of them of 12 tracks; each found by its MBID.
        if parts[:1] == ['search'] and parts[1:4] == ['ws', '2', 'discid']:
            return self.reply(404, '{"error": "Not Found"}')
        if parts[:1] == ['search'] and parts[1:4] == ['ws', '2', 'release']:
            releases = json.loads(self.data['exact'])['releases']
            if len(parts) == 4:
                found = [{'id': r['id'], 'title': r['title'], 'score': 100,
                          'media': [{'format': m.get('format'),
                                     'track-count': m['track-count']}
                                    for m in r['media']]}
                         for r in releases]
                found.insert(1, {'id': '99999999-9999-4999-8999-999999999999',
                                 'title': 'Too Long', 'score': 90,
                                 'media': [{'format': 'CD',
                                            'track-count': 12}]})
                return self.reply(200, json.dumps({'releases': found}))
            for r in releases:
                if r['id'] == parts[4]:
                    return self.reply(200, json.dumps(r))
            return self.reply(404, '{"error": "Not Found"}')
        if len(parts) != 5 or parts[1:4] != ['ws', '2', 'discid']:
            return self.reply(400, '{}')
        kind, discid = parts[0], parts[4]
        # Busy once: 503 with a Retry-After of a second, or 429 without
        # one (madrip waits two seconds).
        if kind in ('busy', 'throttled') and kind not in type(self).busy_seen:
            type(self).busy_seen.add(kind)
            if kind == 'busy':
                return self.reply(503, '{"error": "slow down"}',
                                  headers=[('Retry-After', '1')])
            return self.reply(429, '{"error": "slow down"}')
        # Always busy: for half a minute (a lookup cancelled while it
        # waits), or for two (more than madrip waits for).
        if kind == 'slow':
            return self.reply(503, '{}', headers=[('Retry-After', '30')])
        if kind == 'toolong':
            return self.reply(503, '{}', headers=[('Retry-After', '120')])
        if kind in ('exact', 'busy', 'throttled'):
            return self.reply(200, self.data['exact'].replace('@DISCID@',
                                                              discid))
        if kind == 'toc':
            return self.reply(200, self.data['toc'])
        if kind == 'unknown':
            return self.reply(404, '{"error": "Not Found"}')
        if kind == 'error':
            return self.reply(500, 'oops', 'text/plain')
        if kind == 'garbage':
            return self.reply(200, '<html>not json')
        return self.reply(400, '{}')


def check_hostile(test, madrip, cue, latin1, work, base):
    """Servers that mean harm, and one context asked by several threads."""
    p = subprocess.run([test, cue, latin1, base, 'threads'],
                       capture_output=True, text=True)
    assert p.returncode == 0, (p.returncode, p.stderr)

    out = os.path.join(work, 'badtext')
    p = subprocess.run([madrip, '--no-config', 'rip', '-d', cue, '-o', out,
                        '-f', 'flac', '-n', '%tracknumber%', '-m', 'ctdb',
                        '--verify', 'none', '--cover-art-server',
                        f'{base}/nocaa', '-M', f'ctdb:server={base}/badtext'],
                       capture_output=True)
    said = p.stderr.decode('utf-8')  # all of it is UTF-8
    assert p.returncode == 0, said
    log = glob.glob(os.path.join(glob.escape(out), '*.log'))[0]
    with open(log, encoding='utf-8', newline='') as f:
        text = f.read()
    for t in (said, text):
        assert 'Bad\ufffd\ufffdAlbum' in t, t
        assert not re.search('[\x00-\x08\x0b\x0c\x0e-\x1f\x7f-\x9f]', t), t
        assert not any(line.startswith('FAKE') for line in
                       t.splitlines()), t
    p = subprocess.run([madrip, '--no-config', 'lookup', '-d', cue, '-v',
                        '-m', 'ctdb', '-M', f'ctdb:server={base}/badtext'],
                       capture_output=True)
    assert p.returncode == 0 and b'\x1b' not in p.stdout, p.stdout

    start = time.monotonic()
    p = subprocess.run([madrip, '--no-config', 'lookup', '-d', cue, '-m',
                        'ctdb', '-M', f'ctdb:server={base}/many'],
                       capture_output=True, text=True, timeout=60)
    assert p.returncode == 0, p.stderr
    assert '200 releases found' in p.stdout, p.stdout[:500]
    assert time.monotonic() - start < 30


def check_enhanced_cue(madrip, cue, work, base):
    """An Enhanced CD's cue sheet: its data track after REM SESSION 02,
    and read back without the log, the disc as it is, the second session
    after the gap between them (11400 sectors), as the CTDB is asked."""
    out = work + '-enhanced'
    p = subprocess.run([madrip, '--no-config', 'rip', '-q', '-m', 'none',
                        '--verify', 'none', '-f', 'pcm', '-n',
                        '%tracknumber%', '--data-tracks', 'raw', '-T',
                        'ALBUMARTIST=X', '-T', 'ALBUM=Y', '-d',
                        os.path.join(os.path.dirname(cue), 'enhanced.cue'),
                        '-o', out], capture_output=True, text=True,
                       encoding='utf-8')
    assert p.returncode == 0, p.stderr
    with open(os.path.join(out, 'X - Y.cue'), 'rb') as f:
        sheet = f.read()
    # REM SESSION 02 alone: the first session has none.
    assert sheet.count(b'REM SESSION') == 1, sheet
    two = sheet.index(b'REM SESSION 02\r\nFILE "X - Y - Track 04.bin" '
                      b'BINARY\r\n  TRACK 04 MODE2/2352\r\n'
                      b'    INDEX 01 00:00:00\r\n')
    assert sheet.index(b'TRACK 03 AUDIO') < two, sheet
    # With the log, a disc image's TOC: its data session right after the
    # audio, which the disc's IDs put after the gap, as on the disc.
    with_log = os.path.join(out, 'with-log.cue')
    shutil.copy(os.path.join(out, 'X - Y.log'),
                os.path.join(out, 'with-log.log'))
    with open(with_log, 'wb') as f:
        f.write(sheet)
    os.remove(os.path.join(out, 'X - Y.log'))
    # madrip's, then as IsoBuster writes it, with REM SESSION 01 first:
    # the same disc.
    isobuster = os.path.join(out, 'isobuster.cue')
    with open(isobuster, 'wb') as f:
        f.write(sheet.replace(b'FILE "01.pcm"',
                              b'REM SESSION 01\r\nFILE "01.pcm"', 1))
    for path in (with_log, os.path.join(out, 'X - Y.cue'), isobuster):
        Handler.requests.clear()
        p = subprocess.run([madrip, '--no-config', 'verify', '--verify',
                            'ctdb', '--ctdb-server', f'{base}/unknown-ctdb',
                            path], capture_output=True, text=True,
                           encoding='utf-8')
        assert 'Track 04: data, Mode 2, raw' in p.stderr, p.stderr
        assert 'audio-only' not in p.stderr, p.stderr
        assert ('TOC:         from the log' in p.stderr) == \
            (path == with_log), p.stderr
        tocs = [urllib.parse.parse_qs(q)['toc'] for u, q, _, _ in
                Handler.requests if u.endswith('/lookup2.php')]
        # The audio as disc.cue's, its data track 11400 sectors after
        # its end.
        assert tocs == [['0:450:1500:-13600:13900']], (path, tocs)
    shutil.rmtree(out)


def check_data_left_out(madrip, cue, work, base):
    """A data track not kept is a remark in the cue sheet, and without the
    log the disc's TOC has it all the same: an Enhanced CD's after the gap,
    a mixed-mode disc's before the audio, with a file for each track and
    with one.  Remarks that do not fit are passed over."""
    out = work + '-left-out'

    def asked(path):
        Handler.requests.clear()
        p = subprocess.run([madrip, '--no-config', 'verify', '--verify',
                            'ctdb', '--ctdb-server', f'{base}/unknown-ctdb',
                            path], capture_output=True, text=True,
                           encoding='utf-8')
        assert 'TOC:         from the ' in p.stderr, p.stderr
        tocs = [urllib.parse.parse_qs(q)['toc'] for u, q, _, _ in
                Handler.requests if u.endswith('/lookup2.php')]
        assert len(tocs) == 1, (path, tocs, p.stderr)
        return tocs[0][0], p.stderr

    for disc, number in ('enhanced', 4), ('mixed', 1):
        for one in (), ('--single-file',):
            shutil.rmtree(out, ignore_errors=True)
            p = subprocess.run([madrip, '--no-config', 'rip', '-q', '-m',
                                'none', '--verify', 'none', '-f', 'flac',
                                *one, '-n', '%album%' if one else
                                '%tracknumber%', '-T', 'ALBUMARTIST=X', '-T',
                                'ALBUM=Y', '-d',
                                os.path.join(os.path.dirname(cue),
                                             disc + '.cue'), '-o', out],
                               capture_output=True, text=True,
                               encoding='utf-8')
            assert p.returncode == 0, p.stderr
            path = glob.glob(os.path.join(out, '*.cue'))[0]
            with open(path, 'rb') as f:
                sheet = f.read()
            lines = re.findall(rb'REM DATA TRACK (\d+) START (\d+) '
                               rb'LENGTH (\d+)\r\n', sheet)
            assert [int(x[0]) for x in lines] == [number], sheet
            assert sheet.index(b'REM DATA') < sheet.index(b'FILE'), sheet
            logged, err = asked(path)
            assert 'from the log' in err, err
            os.remove(path[:-4] + '.log')
            alone, err = asked(path)
            assert 'from the cue sheet' in err and 'audio-only' not in err, err
            assert alone == logged and '-' in alone, (disc, one, alone, logged)
            if disc == 'enhanced':
                assert alone == '0:450:1500:-13600:13900', alone
            # Wrong, or not madrip's: only remarks.
            line = b'REM DATA TRACK %s START %s LENGTH %s\r\n' % lines[0]
            n, start, length = lines[0]
            # (One file does not say where a data track before it was.)
            moved = int(start) + (1 if disc == 'mixed' else -1)
            for bad in (b'',
                        b'' if one and disc == 'mixed' else
                        line.replace(b'START ' + start, b'START %d' % moved),
                        line.replace(b'TRACK ' + n, b'TRACK 09'),
                        line.replace(b'TRACK ' + n, b'TRACK 0'),
                        line.replace(b'LENGTH ' + length, b'LENGTH 0'),
                        line.replace(b'LENGTH ' + length,
                                     b'LENGTH 99999999999999999999'),
                        line.replace(b'\r\n', b' MORE\r\n'),
                        line + line,
                        b'REM DATA\r\n', b'REM DATA TRACK\r\n',
                        b'REM DATA "unclosed\r\n', b'REM "unclosed\r\n'):
                with open(path, 'wb') as f:
                    f.write(sheet.replace(line, bad))
                toc, err = asked(path)
                assert 'audio-only' in err and '-' not in toc, (bad, toc, err)
    shutil.rmtree(out)


def main():
    test, madrip, cue, latin1, bin_path, data, work = sys.argv[1:8]
    metaflac = sys.argv[8] if len(sys.argv) > 8 and sys.argv[8] else None
    ctdbfix = sys.argv[9] if len(sys.argv) > 9 else None
    with open(os.path.join(data, 'mb-discid.json'), encoding='utf-8') as f:
        exact = f.read()
    with open(os.path.join(data, 'mb-toc.json'), encoding='utf-8') as f:
        toc = f.read()
    json.loads(exact)
    json.loads(toc)
    with open(bin_path, 'rb') as f:
        disc = f.read()
        Handler.data = {'exact': exact, 'toc': toc, 'dbar': dbar(disc),
                        'bin': disc}
    with open(os.path.join(data, 'ctdb-meta.xml'), 'rb') as f:
        Handler.data['ctdbmeta'] = f.read()

    server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    base = f'http://127.0.0.1:{server.server_address[1]}'

    # The library.
    p = subprocess.run([test, cue, latin1, base], capture_output=True,
                       text=True)
    if p.returncode != 0:
        sys.exit(f'test_metadata failed:\n{p.stderr}')
    lib_requests = list(Handler.requests)
    offset_requests = [r for r in lib_requests if r[0].endswith('/ar/'
                       'accuraterip/DriveOffsets.bin')]
    assert len(offset_requests) == 1, offset_requests  # the second, cached
    # Every request but the one cancelled before it was sent, on one
    # connection (the cancelled one may open its own), and the two lookups
    # in contexts of their own (busy for long) on theirs.
    assert Handler.connections <= 4, \
        f'{Handler.connections} connections for {len(lib_requests)} requests'
    for path, query, agent, accept in lib_requests:
        if '/accuraterip/' in path:
            continue
        assert agent == 'madrip-test/1.0', agent
        if path.endswith('/lookup2.php'):
            assert accept == 'application/xml', accept
            q = urllib.parse.parse_qs(query)
            assert q['toc'] == ['0:450:1500:2200'], q
            continue
        assert accept == 'application/json', accept
        if path.startswith('/search/ws/2/release'):
            continue  # test_search's: its queries are checked below
        q = urllib.parse.parse_qs(query)
        assert q['fmt'] == ['json'], q
        assert q['toc'] == ['1 3 2350 150 600 1650'], q
        assert q['cdstubs'] == ['no'], q
        assert 'recordings' in q['inc'][0], q
        assert path.endswith('/KG.NY06lnFMeS7Ks1mw0UPzgJX4-'), path

    # madrip lookup and rip, with the metadata.
    # The work directory, and those beside it (WORK-verify, WORK-plain-...)
    # that the checks below use: a run starts from none of an earlier one's.
    for old in [work, *glob.glob(glob.escape(work) + '-*')]:
        shutil.rmtree(old, ignore_errors=True)
    os.makedirs(work)
    server_option = f'musicbrainz:server={base}/exact'
    p = subprocess.run([madrip, 'lookup', '-d', cue, '-M', server_option,
                        '-M', 'musicbrainz:interval=0',
                        '-M', f'ctdb:server={base}/ctdbmeta'],
                       capture_output=True, text=True, encoding='utf-8')
    assert p.returncode == 0, p.stderr
    out = p.stdout
    assert 'MusicBrainz disc ID: KG.NY06lnFMeS7Ks1mw0UPzgJX4-' in out, out
    # The default providers: MusicBrainz's, the CD-Text, then the CTDB's
    # Discogs and freedb releases.
    assert '6 releases found' in out, out
    assert '1. [musicbrainz, disc ID] The Testers & Ms. Guest' in out, out
    assert '3. [cdtext, disc ID] The Testers' in out, out
    assert '4. [ctdb, disc ID] freedb: Testers \u2013 Test Disc' in out, out
    assert '5. [ctdb, close TOC] Discogs 929815: The Testers' in out, out
    assert 'cdtoc/attach' not in out, out
    # MusicBrainz busy once: asked again after its Retry-After (1 s), or
    # 2 s without one, even with no interval; then found.
    # (The library's test was busy once already.)
    Handler.busy_seen.clear()
    for kind, least in (('busy', 1.0), ('throttled', 2.0)):
        before = len(Handler.requests)
        start = time.monotonic()
        p = subprocess.run([madrip, 'lookup', '-d', cue, '-m', 'musicbrainz',
                            '-M', f'musicbrainz:server={base}/{kind}',
                            '-M', 'musicbrainz:interval=0'],
                           capture_output=True, text=True, encoding='utf-8')
        took = time.monotonic() - start
        assert p.returncode == 0, p.stderr
        assert '1. [musicbrainz, disc ID]' in p.stdout, p.stdout
        asked = [r for r in Handler.requests[before:]
                 if r[0].startswith(f'/{kind}/')]
        assert len(asked) == 2, asked
        assert took >= least - 0.05, (kind, took)
    # A disc MusicBrainz does not know: its page adding it.
    p = subprocess.run([madrip, 'lookup', '-d', cue, '-m', 'musicbrainz',
                        '-M', f'musicbrainz:server={base}/unknown',
                        '-M', 'musicbrainz:interval=0'],
                       capture_output=True, text=True, encoding='utf-8')
    assert p.returncode == 0, p.stderr
    assert '0 releases found' in p.stdout, p.stdout
    assert ('To add it to its release there:\n  https://musicbrainz.org/'
            'cdtoc/attach?id=KG.NY06lnFMeS7Ks1mw0UPzgJX4-&tracks=3&toc=1+3+'
            '2350+150+600+1650\n') in p.stdout, p.stdout

    ar = ['--accuraterip-server', f'{base}/ar', '--ctdb-server', f'{base}/ctdb']
    caa = ['--cover-art-server', f'{base}/caa']
    nocaa = ['--cover-art-server', f'{base}/nocaa']
    p = subprocess.run([madrip, 'rip', '-d', cue, '-o', work, *ar, *caa,
                        '-n', '%tracknumber%[ - %title%]',
                        '-M', server_option, '-M', 'musicbrainz:interval=0',
                        '-T', 'COMMENT=from -T'],
                       capture_output=True, text=True, encoding='utf-8')
    assert p.returncode == 0, p.stderr
    assert p.stderr.count('AccurateRip: accurate, confidence 9 (v2) + 0 '
                          '(v1) of 9') == 3, p.stderr
    assert 'AccurateRip: 3 of 3 tracks accurate' in p.stderr, p.stderr
    assert 'cdtoc/attach' not in p.stderr, p.stderr  # MusicBrainz knows it
    # AccurateRip, first, vouches for every track: the CTDB, asked (with
    # its TOC), is not needed.
    assert p.stderr.count('Verified by AccurateRip') == 3, p.stderr
    assert 'Verified: 3 of 3 tracks' in p.stderr, p.stderr
    assert 'CTDB: accurate' not in p.stderr, p.stderr
    asked = [r for r in Handler.requests[len(lib_requests):]
             if r[0] == '/ctdb/lookup2.php']
    # Once to verify; once for the ctdb provider's metadata, from the same
    # server.
    verify = [r for r in asked if 'metadata=none' in r[1]]
    assert len(verify) == 1, asked
    assert len([r for r in asked if 'metadata=extensive' in r[1]]) == 1, \
        asked
    query = urllib.parse.parse_qs(verify[0][1])
    assert {k: v[0] for k, v in query.items() if k != 'toc'} == {
        'version': '3', 'ctdb': '1', 'fuzzy': '0', 'metadata': 'none'}, query
    assert re.fullmatch(r'0(:\d+){3}', query['toc'][0]), query
    # The CTDB first: tracks 1 and 2 agree with all 7 of its rips, track 3
    # with the 5 of one entry; AccurateRip is not asked.
    p2 = subprocess.run([madrip, 'rip', '-d', cue, '-o',
                         work + '-ctdb-first', '-f', 'pcm',
                         '-m', 'none', *ar, *nocaa,
                         '--verify', 'ctdb,accuraterip'],
                        capture_output=True, text=True, encoding='utf-8')
    assert p2.returncode == 0, p2.stderr
    assert p2.stderr.count('CTDB: accurate, confidence 7 of 7') == 2, p2.stderr
    assert p2.stderr.count('CTDB: accurate, confidence 5 of 7') == 1, \
        p2.stderr
    assert 'CTDB: 3 of 3 tracks accurate' in p2.stderr, p2.stderr
    assert p2.stderr.count('Verified by the CTDB') == 3, p2.stderr
    assert 'AccurateRip: accurate' not in p2.stderr, p2.stderr
    names = audio(work)
    assert names == ['01 - First Track.flac', '02 - Second Track.flac',
                     '03 - Third_ Track_.flac'], names
    # The cover: the release's, 500 pixels, beside the log and in each
    # file.
    asked = [r[0] for r in Handler.requests if r[0].startswith('/caa/')]
    assert asked == ['/caa/release/11111111-1111-4111-8111-111111111111/'
                     'front-500'], asked
    with open(os.path.join(work, 'cover.png'), 'rb') as f:
        assert f.read() == COVER
    assert 'cover art: 3x2 PNG, from the Cover Art Archive' in p.stderr, \
        p.stderr
    for n in names:
        assert 6 in flac_blocks(os.path.join(work, n)), n  # PICTURE
    # The cue sheet: EAC's "gaps appended" layout, track 2's two-second
    # pregap at the end of track 1's file.
    lookup = subprocess.run([madrip, 'lookup', '-d', cue, '-m', 'none'],
                            capture_output=True, text=True).stdout
    freedb = next(line.split()[-1] for line in lookup.splitlines()
                  if line.startswith('freedb'))
    name = 'The Testers & Ms. Guest - Noise Café'
    check_verify(madrip, cue, work, name, ar, nocaa)
    if ctdbfix:
        toc = '0:450:1500:2200'
        Handler.data['repairctdb'] = repair_entry(
            disc, toc, ctdbfix, work, f'{base}/repairctdb/parity/7')
        # The same entry, its parity data with one error more in a column
        # (of its last row, which adds the same to every syndrome).
        xml, parity = Handler.data['repairctdb']
        parity = bytearray(parity)
        for x in range(8):
            parity[2 * (x * 2 * 5880 + 1)] ^= 0x01
        Handler.data['badparity'] = (
            xml.replace('/repairctdb/', '/badparity/'), bytes(parity))
        # Its parity data where nobody is, but for the mirror given.
        Handler.data['elsewhere'] = (
            xml.replace(f'{base}/repairctdb', 'http://127.0.0.1:1'), b'')
        Handler.data['shiftrepair'] = repair_entry(
            disc, toc, ctdbfix, work, f'{base}/shiftrepair/parity/7', -77)
        Handler.data['fuzzyrepair'] = repair_entry(
            disc, toc, ctdbfix, work, f'{base}/fuzzyrepair/parity/8',
            entries=[('0:450:1500:2210', 50, 9), ('0:600:1500:2200', 3, 8)])
        Handler.data['startrepair'] = repair_entry(
            bytes(32 * 2352) + disc[:2200 * 2352], '32:482:1532:2232', ctdbfix,
            work, f'{base}/startrepair/parity/7')
        check_repair(madrip, cue, disc, work + '-repair', base, nocaa)
        silent = gap_disc(disc)
        for kind, data in ('gaprepair', silent), \
                ('gapnoise', damage(silent, [445 * 588])):
            Handler.data[kind] = repair_entry(data, toc, ctdbfix, work,
                                              f'{base}/{kind}/parity/7')
        check_gaps(madrip, disc, work + '-gaps', base)
    with open(os.path.join(work, name + '.cue'), 'rb') as f:
        sheet = f.read()
    assert sheet.startswith(b'REM '), sheet[:8]  # UTF-8, no BOM
    # The version madrip is, as it says it.
    version = subprocess.run([madrip, '--version'], capture_output=True,
                             text=True, check=True).stdout.split()[1]
    want = '\r\n'.join([
        'REM DATE 2026',
        'REM DISCID ' + freedb.upper(),
        'REM COMMENT "madrip %s"' % version,
        'CATALOG 0724384960650',
        'PERFORMER "The Testers & Ms. Guest"',
        'TITLE "Noise Café"',
        'FILE "01 - First Track.flac" WAVE',
        '  TRACK 01 AUDIO',
        '    TITLE "First Track"',
        '    PERFORMER "A. Singer feat. Ms. Guest"',
        '    ISRC GBAYE2600001',
        '    INDEX 01 00:00:00',
        # Not MusicBrainz's ISRC for track 2: the disc has none.
        '  TRACK 02 AUDIO',
        '    TITLE "Second Track"',
        '    PERFORMER "The Testers"',
        # De-emphasised by default: no PRE, which players would apply again.
        '    FLAGS DCP',
        '    INDEX 00 00:04:00',
        'FILE "02 - Second Track.flac" WAVE',
        '    INDEX 01 00:00:00',
        'FILE "03 - Third_ Track_.flac" WAVE',
        '  TRACK 03 AUDIO',
        '    TITLE "Third: Track?"',
        '    PERFORMER "The Testers"',
        '    INDEX 01 00:00:00',
        '']).encode()
    assert sheet == want, (sheet.decode(), want.decode())

    # The log, and its checksum.
    log_path = os.path.join(work, name + '.log')
    with open(log_path, encoding='utf-8') as f:
        log = f.read()
    for want_line in ('Read offset:    +0 samples (a disc image needs none)',
                      'Cover art:      3x2 PNG, from the Cover Art Archive; '
                      'embedded, saved as cover.png',
                      'Pregaps:        from the image',
                      'MusicBrainz ID: KG.NY06lnFMeS7Ks1mw0UPzgJX4-',
                      'Release:        The Testers & Ms. Guest',
                      'AccurateRip:  3 of 3 tracks accurate',
                      'Result:       3 of 3 tracks read exactly',
                      '    2     450    1050  00:14.00  00:02.00  audio'):
        assert want_line in log, (want_line, log)
    assert log.splitlines()[-1].startswith(
        '==== madrip log checksum (SHA-256) '), log.splitlines()[-1]
    p = subprocess.run([madrip, 'check-log', log_path], capture_output=True,
                       text=True)
    assert p.returncode == 0 and 'checksum matches' in p.stdout, p.stdout
    # After an option, which changes nothing for it.
    p = subprocess.run([madrip, '--no-config', 'check-log', log_path],
                       capture_output=True, text=True)
    assert p.returncode == 0 and 'checksum matches' in p.stdout, p.stderr
    with open(log_path, 'r+b') as f:  # change one byte
        f.seek(10)
        c = f.read(1)
        f.seek(10)
        f.write(bytes([c[0] ^ 1]))
    p = subprocess.run([madrip, 'check-log', log_path], capture_output=True,
                       text=True)
    assert p.returncode == 3 and 'CHANGED' in p.stdout, p.stdout
    p = subprocess.run([madrip, 'check-log', os.path.join(work, name + '.cue')],
                       capture_output=True, text=True)
    assert p.returncode == 3 and 'no madrip checksum' in p.stdout, p.stdout

    if metaflac:
        tags = subprocess.run(
            [metaflac, '--export-tags-to=-',
             os.path.join(work, '01 - First Track.flac')],
            capture_output=True, check=True, text=True,
            encoding='utf-8', env=TOOL_ENV).stdout.splitlines()
        for want in ('TITLE=First Track', 'ALBUM=Noise Café',
                     'ARTIST=A. Singer feat. Ms. Guest',
                     'MUSICBRAINZ_DISCID=KG.NY06lnFMeS7Ks1mw0UPzgJX4-',
                     'TRACKTOTAL=3', 'COMMENT=from -T',
                     # The disc's own ISRC wins over MusicBrainz's.
                     'ISRC=GBAYE2600001'):
            assert want in tags, (want, tags)
        assert 'ISRC=GBAYE2600099' not in tags, tags

    # A close TOC alone is not used without --release.
    out2 = os.path.join(work, 'close')
    p = subprocess.run([madrip, 'rip', '-d', cue, '-o', out2, '-t', '1',
                        '-n', '%tracknumber%[ - %title%]',
                        '--accuraterip-server', f'{base}/unknown-ar',
                        '--ctdb-server', f'{base}/unknown-ctdb', *nocaa,
                        '-m', 'musicbrainz',
                        '-M', f'musicbrainz:server={base}/toc',
                        '-M', 'musicbrainz:interval=0'],
                       capture_output=True, text=True, encoding='utf-8')
    assert p.returncode == 0, p.stderr
    assert 'only close ones' in p.stderr, p.stderr
    # Not knowing the disc ID, MusicBrainz's page adding it is given, in
    # the messages and the log.
    add = ('https://musicbrainz.org/cdtoc/attach?id=KG.NY06lnFMeS7Ks1mw0UPzgJX4-'
           '&tracks=3&toc=1+3+2350+150+600+1650')
    assert f'MusicBrainz does not know this disc\'s ID; it can be added to ' \
        f'its release there: {add}' in p.stderr, p.stderr
    close_log = next(os.path.join(d, f) for d, _, names in os.walk(out2)
                     for f in names if f.endswith('.log'))
    with open(close_log, encoding='utf-8') as f:
        assert f'not in MusicBrainz; to add it: {add}' in f.read()
    assert 'AccurateRip does not know this disc yet' in p.stderr, p.stderr
    # At a terminal, which release is asked: the close one, 1, chosen.
    if os.name != 'nt':
        out3 = os.path.join(work, 'asked')
        text = rip_at_terminal(
            [madrip, 'rip', '-d', cue, '-o', out3, '-t', '1', '-f', 'pcm',
             '-n', '%tracknumber%[ - %title%]',
             '--accuraterip-server', f'{base}/unknown-ar',
             '--ctdb-server', f'{base}/unknown-ctdb', *nocaa,
             '-m', 'musicbrainz', '-M', f'musicbrainz:server={base}/toc',
             '-M', 'musicbrainz:interval=0'], b'1\n')
        assert 'close TOC' in text and 'Which release tags it (1-1, 0 for ' \
            'none; Enter: 0)?' in text, text
        assert '01 - One.pcm' in audio(out3), audio(out3)
    # A rip stopped part way, gone on with: the tracks whose lossless
    # files AccurateRip vouches for are kept, the rest ripped again.
    resumed = os.path.join(work, 'resumed')
    def rip_resumed(*more, formats='wav,pcm'):
        return subprocess.run(
            [madrip, 'rip', '-d', cue, '-o', resumed, '-f', formats,
             '-m', 'none', '-n', '%tracknumber%', *ar, *nocaa,
             '--verify', 'accuraterip', *more],
            capture_output=True, text=True, encoding='utf-8')
    pr = rip_resumed()
    assert pr.returncode == 0, pr.stderr
    track = {n: os.path.join(resumed, 'wav', f'0{n}.wav') for n in (1, 2, 3)}
    pcm = {n: os.path.join(resumed, 'pcm', f'0{n}.pcm') for n in (1, 2, 3)}
    first = {n: os.path.getmtime(track[n]) for n in (1, 2, 3)}
    with open(track[1], 'rb') as f:
        whole = f.read()
    with open(track[2], 'r+b') as f:  # cut short, as a rip killed mid-write
        f.truncate(len(whole) // 3)
    os.remove(pcm[3])  # never written
    pr = rip_resumed()
    assert pr.returncode == 1, pr.stderr  # without --resume: refused
    assert '--resume keeps the tracks' in pr.stderr, pr.stderr
    pr = rip_resumed('--resume')
    assert pr.returncode == 0, pr.stderr
    assert 'track 1: kept from the rip before' in pr.stderr, pr.stderr
    assert 'track 2: kept' not in pr.stderr and \
        'track 3: kept' not in pr.stderr, pr.stderr
    assert 'Track 01: kept from the rip before, not read again' in pr.stderr
    assert pr.stderr.count('AccurateRip: accurate') == 3, pr.stderr
    assert 'AccurateRip: 3 of 3 tracks accurate' in pr.stderr, pr.stderr
    assert os.path.getmtime(track[1]) == first[1]  # its audio not written
    assert os.path.getsize(track[2]) == len(whole) or \
        os.path.getsize(track[2]) > len(whole) // 3
    assert os.path.exists(pcm[3])
    log = next(os.path.join(resumed, 'wav', f)
               for f in os.listdir(os.path.join(resumed, 'wav'))
               if f.endswith('.log'))
    with open(log, encoding='utf-8') as f:
        text = f.read()
    assert text.count('Kept:         from the rip before') == 1, text
    # A lossy rip has no audio to check: nothing kept, all ripped again.
    if any(line.split()[:1] == ['mp3'] and '(not built)' not in line
           for line in subprocess.run([madrip, 'formats'],
                                      capture_output=True,
                                      text=True).stdout.splitlines()):
        pr = rip_resumed('--resume', formats='mp3')
        assert pr.returncode == 0, pr.stderr
        pr = rip_resumed('--resume', formats='mp3')
        assert pr.returncode == 0, pr.stderr
        assert 'kept from the rip before' not in pr.stderr, pr.stderr
    # Nothing a database vouches for: nothing kept.
    pr = rip_resumed('--resume', '--accuraterip-server', f'{base}/unknown-ar')
    assert pr.returncode == 0, pr.stderr
    assert 'kept from the rip before' not in pr.stderr, pr.stderr

    # AccurateRip knowing it otherwise: the rip is not verified, and says
    # so with exit status 3.
    contra = work + '-contradicted'
    pc = subprocess.run([madrip, 'rip', '-d', cue, '-o', contra, '-t', '1',
                        '-f', 'pcm', '-m', 'none', *nocaa,
                        '--accuraterip-server', f'{base}/badar',
                        '--ctdb-server', f'{base}/unknown-ctdb',
                        '--verify', 'accuraterip,ctdb'],
                       capture_output=True, text=True, encoding='utf-8')
    assert pc.returncode == 3, (pc.returncode, pc.stderr)
    assert 'AccurateRip: no match among 9 rips' in pc.stderr, pc.stderr
    assert 'Not verified: a database knows it' in pc.stderr, pc.stderr
    assert 'a database contradicts some' in pc.stderr, pc.stderr
    log = next(os.path.join(d, f) for d, _, names in os.walk(contra)
               for f in names if f.endswith('.log'))
    with open(log, encoding='utf-8') as f:
        text = f.read()
    assert ('Verified:     NO: a database knows it, and none of its rips '
            'matches\n') in text, text
    assert 'Contradicted: 1 tracks' in text, text

    # Another pressing's rips alone: AccurateRip's matched with the samples
    # shifted, by v1, or by v2 at the CTDB's shift.  The CTDB's rips at other
    # offsets are counted, shifted either way, as CUETools does: alone, or
    # with others unshifted.
    for how, flags, want, confidences in (
            ('accuraterip', ['--accuraterip-server', f'{base}/shiftar'],
             ['AccurateRip, by another pressing\'s rips (9 of 9), +123 '
              'samples apart'] * 3, []),
            ('ctdb', ['--ctdb-server', f'{base}/shiftctdb'],
             ['the CTDB'] * 3,
             ['7 of 7 (0 at this offset, 7 at -77 samples)'] * 2 +
             ['5 of 7 (0 at this offset, 5 at -77 samples)']),
            ('ctdb', ['--ctdb-server', f'{base}/mixedctdb'],
             ['the CTDB'] * 3,
             ['14 of 14 (7 at this offset, 7 at -77 samples)'] * 2 +
             ['10 of 14 (5 at this offset, 5 at -77 samples)']),
            # AccurateRip's by v2 alone: at the CTDB's shift...
            ('accuraterip,ctdb',
             ['--ctdb-server', f'{base}/shiftctdb2', '--accuraterip-server',
              f'{base}/shiftar2'],
             ['AccurateRip, by another pressing\'s rips (9 of 9), +123 '
              'samples apart'] * 3, []),
            # ...or, without the CTDB, at its sector 450's, in the tracks
            # long enough to have one.
            ('accuraterip',
             ['--accuraterip-server', f'{base}/shiftar2', '-t', '2,3'],
             ['AccurateRip, by another pressing\'s rips (9 of 9), +123 '
              'samples apart'] * 2, [])):
        out = work + '-pressing-' + flags[1].rsplit('/', 1)[1]
        pp = subprocess.run([madrip, 'rip', '-d', cue, '-f', 'pcm', '-m',
                             'none', *nocaa, *flags, '--verify', how,
                             '-o', out],
                            capture_output=True, text=True, encoding='utf-8')
        assert pp.returncode == 0, (how, pp.stderr)
        got = re.findall(r'Verified by (.*)', pp.stderr)
        assert got == want, (how, got, pp.stderr)
        # The summary counts AccurateRip's shifted matches, and says where.
        if want[0].startswith('AccurateRip'):
            assert (f'AccurateRip: {len(want)} of {len(want)} tracks '
                    'accurate, at +123 samples\n') in pp.stderr, pp.stderr
        log = next(os.path.join(d, f) for d, _, names in os.walk(out)
                   for f in names if f.endswith('.log'))
        with open(log, encoding='utf-8') as f:
            text = f.read()
        got = re.findall(r'CTDB: +CRC [0-9A-F]{8}: accurate, confidence (.*)',
                         text)
        assert not confidences or got == confidences, (flags, got, text)
        if want[0].startswith('AccurateRip'):
            assert (f'AccurateRip:  {len(want)} of {len(want)} tracks '
                    'accurate, at +123 samples\n') in text, text

    # Plain first (with paranoia asked for): a track AccurateRip knows is
    # read without it and kept; one it knows otherwise is read again with
    # paranoia after the disc's first pass, the two reads alike, and still
    # not verified.  Re-read instead of paranoia: read plainly again, the
    # two reads alike; a track it vouches for read once.  The files are
    # the same as without paranoia, and no read is left behind.
    plain_base = work + '-plain-base'
    pb = subprocess.run([madrip, 'rip', '-q', '-d', cue, '-f', 'pcm', '-m',
                         'none', *nocaa, '--verify', 'none', '--deemphasis',
                         'never', '-n', '%tracknumber%', '-o', plain_base],
                        capture_output=True, text=True, encoding='utf-8')
    assert pb.returncode == 0, pb.stderr
    for which, code, want, secure in (
            ('ar', 0, 'Read plainly: the databases vouch for it',
             ['--secure-read', 'paranoia']),
            ('badar', 3, 'Reads: ', ['--secure-read', 'paranoia']),
            ('ar', 0, 'Read plainly: the databases vouch for it', []),
            ('badar', 3, 'Reads: ', [])):
        reread = not secure  # re-read, the default
        out = work + '-plain-' + which + ('-reread' if reread else '')
        pp = subprocess.run([madrip, 'rip', '-d', cue, '-f', 'pcm', '-m',
                             'none', *nocaa, '-p', 'full', '--deemphasis',
                             'never', '-n', '%tracknumber%',
                             '--verify', 'accuraterip',
                             '--accuraterip-server', f'{base}/{which}',
                             *secure, '-o', out],
                            capture_output=True, text=True, encoding='utf-8')
        assert pp.returncode == code, (which, pp.returncode, pp.stderr)
        assert pp.stderr.count(want) == 3, (which, pp.stderr)
        same = ('Each sector read alike 2 times\n' if reread
                else '2 of 2 the same\n')
        assert pp.stderr.count(same) == \
            (3 if which == 'badar' else 0), (which, reread, pp.stderr)
        # Read again sector by sector: no whole-read count, nor a blank
        # line after the sectors' own.
        if reread:
            assert ' the same\n' not in pp.stderr and \
                'times\n\n' not in pp.stderr, pp.stderr
        kind = 'plain' if reread else 'paranoia'
        if which == 'badar':
            assert pp.stderr.count(f'({kind}, kept)') == 3, pp.stderr
            assert pp.stderr.index('read again with paranoia' if not
                                   reread else 'read again plainly') < \
                pp.stderr.index('Track 01'), pp.stderr
        for name in ('01.pcm', '02.pcm', '03.pcm'):
            with open(os.path.join(out, name), 'rb') as f, \
                    open(os.path.join(plain_base, name), 'rb') as g:
                assert f.read() == g.read(), (which, name)
        assert not [f for f in os.listdir(out) if '.madrip-read' in f], \
            os.listdir(out)
    with open(os.path.join(work + '-plain-badar',
                           'Unknown Artist - Unknown Album '
                           '[KG.NY06lnFMeS7Ks1mw0UPzgJX4-].log'),
              encoding='utf-8') as f:
        text = f.read()
    assert re.search(r"Reads: +[0-9A-F]{8}, plain, the disc's first pass\n"
                     r" +[0-9A-F]{8}, paranoia, kept\n"
                     r"  Agreeing:     2 of 2 reads", text), text
    # Without it, paranoia from the start (re-read reads plainly first
    # whatever it says).
    pn = subprocess.run([madrip, 'rip', '-d', cue, '-f', 'pcm', '-m', 'none',
                         *nocaa, '-p', 'full', '--no-plain-first',
                         '--secure-read', 'paranoia',
                         '--verify', 'accuraterip',
                         '--accuraterip-server', f'{base}/ar',
                         '-o', work + '-plain-off'],
                        capture_output=True, text=True, encoding='utf-8')
    assert pn.returncode == 0 and 'Read plainly' not in pn.stderr, pn.stderr

    # Neither database knows it: not verified, which is no failure.
    assert 'CTDB does not know this disc yet' in p.stderr, p.stderr
    assert 'Not verified' in p.stderr, p.stderr
    assert 'track 1 is not verified: no database knows it' in p.stderr, \
        p.stderr
    assert audio(out2) == ['01.flac'], audio(out2)
    p = subprocess.run([madrip, 'rip', '-q', '-d', cue, '-o', out2, '-t', '1',
                        '-n', '%tracknumber%[ - %title%]',
                        '--accuraterip-server', f'{base}/unknown-ar',
                        '--ctdb-server', f'{base}/unknown-ctdb', *nocaa,
                        '-m', 'musicbrainz', '--release', '1',
                        '-M', f'musicbrainz:server={base}/toc',
                        '-M', 'musicbrainz:interval=0'],
                       capture_output=True, text=True, encoding='utf-8')
    assert p.returncode == 0, p.stderr
    assert '01 - One.flac' in audio(out2), audio(out2)
    # That release has no cover: none, and the log says so.
    assert not os.path.exists(os.path.join(out2, 'cover.png'))
    # This rip's log: the first rip here, without a release, wrote
    # Unknown Artist - Unknown Album [ID].log (the order os.listdir() gives
    # differs between systems).
    logs = [f for f in os.listdir(out2)
            if f.endswith('.log') and not f.startswith('Unknown Artist')]
    assert len(logs) == 1, os.listdir(out2)
    with open(os.path.join(out2, logs[0]), encoding='utf-8') as f:
        assert 'Cover art:      none for this release' in f.read()
    assert 6 not in flac_blocks(os.path.join(out2, '01 - One.flac'))

    # A connection that fails is tried again, three times in all; then the
    # rip goes on without the cover.
    for name, has in ('flakycaa', True), ('deadcaa', False):
        out = os.path.join(work, name)
        p = subprocess.run([madrip, 'rip', '-q', '-d', cue, '-o', out, '-t',
                            '1', '-n', '%tracknumber%', *ar,
                            '--cover-art-server', f'{base}/{name}',
                            '-M', server_option, '-M',
                            'musicbrainz:interval=0', '--release', '1'],
                           capture_output=True, text=True, encoding='utf-8')
        assert p.returncode == 0, p.stderr
        asked = [r[0] for r in Handler.requests
                 if r[0].startswith(f'/{name}/')]
        # libcurl asks once more by itself on a connection it had kept.
        assert len(asked) in ((3,) if has else (3, 4)), asked
        assert os.path.exists(os.path.join(out, 'cover.png')) == has, p.stderr
        assert ('going on without it' in p.stderr) == (not has), p.stderr

    # No cover art asked for: none fetched.
    out4 = os.path.join(work, 'nocover')
    before = len(Handler.requests)
    p = subprocess.run([madrip, 'rip', '-q', '-d', cue, '-o', out4, '-t', '1',
                        '-n', '%tracknumber%', *ar, *caa, '--no-cover-art',
                        '-M', server_option, '-M', 'musicbrainz:interval=0'],
                       capture_output=True, text=True, encoding='utf-8')
    assert p.returncode == 0, p.stderr
    assert not any(r[0].startswith('/caa/')
                   for r in Handler.requests[before:]), Handler.requests
    assert not os.path.exists(os.path.join(out4, 'cover.png'))
    log = next(f for f in os.listdir(out4) if f.endswith('.log'))
    with open(os.path.join(out4, log), encoding='utf-8') as f:
        assert 'Cover art:      off' in f.read()

    # Embedded only, or saved only.
    for option, embedded, saved in (('--no-cover-embed', False, True),
                                    ('--cover-file=', True, False)):
        out6 = os.path.join(work, 'cover' + option)
        p = subprocess.run([madrip, 'rip', '-q', '-d', cue, '-o', out6,
                            '-t', '1', '-n', '%tracknumber%', *ar, *caa,
                            option, '-M', server_option,
                            '-M', 'musicbrainz:interval=0'],
                           capture_output=True, text=True, encoding='utf-8')
        assert p.returncode == 0, p.stderr
        assert (6 in flac_blocks(os.path.join(out6, '01.flac'))) == embedded
        assert os.path.exists(os.path.join(out6, 'cover.png')) == saved
        log = next(f for f in os.listdir(out6) if f.endswith('.log'))
        with open(os.path.join(out6, log), encoding='utf-8') as f:
            text = f.read()
        assert ('embedded' if embedded else 'not embedded') in text, text
        assert ('saved as cover.png' if saved else 'not saved') in text, text

    # Opus and MP3 keep it when their tags are written again (the album's
    # gain, at the end).
    formats = subprocess.run([madrip, 'formats'], capture_output=True,
                             text=True).stdout
    built = [n for n in ('opus', 'mp3')
             if any(line.split()[:1] == [n] and '(not built)' not in line
                    for line in formats.splitlines())]
    if built:
        out5 = os.path.join(work, 'lossy')
        p = subprocess.run([madrip, 'rip', '-q', '-d', cue, '-o', out5,
                            '-t', '1', '-f', ','.join(built),
                            '-n', '%tracknumber%', *ar, *caa,
                            '-M', server_option, '-M', 'musicbrainz:interval=0'],
                           capture_output=True, text=True, encoding='utf-8')
        assert p.returncode == 0, p.stderr
        for n in built:
            sub = os.path.join(out5, n) if len(built) > 1 else out5
            with open(os.path.join(sub, f'01.{n}'), 'rb') as f:
                data = f.read()
            if n == 'opus':
                assert b'METADATA_BLOCK_PICTURE=' in data
                assert b'R128_ALBUM_GAIN=' in data
            else:
                assert b'APIC' in data and COVER in data
                assert b'REPLAYGAIN_ALBUM_GAIN' in data

    # A provider that fails does not stop the rip.
    out3 = os.path.join(work, 'failing')
    p = subprocess.run([madrip, 'rip', '-d', cue, '-o', out3, '-t', '2',
                        '-n', '%tracknumber%[ - %title%]',
                        '--accuraterip-server', f'{base}/unknown-ar',
                        '--ctdb-server', f'{base}/unknown-ctdb', *nocaa,
                        '-M', f'musicbrainz:server={base}/error',
                        '-M', 'musicbrainz:interval=0'],
                       capture_output=True, text=True, encoding='utf-8')
    assert p.returncode == 0, p.stderr
    assert 'going on without it' in p.stderr, p.stderr
    # CD-Text, the next provider, gave the names.
    assert audio(out3) == ['02 - Second.flac'], audio(out3)

    # A search by artist and title, where the disc ID finds nothing: the
    # releases with a CD of 3 tracks, fetched whole; the one of 12, not.
    search_server = ['-M', f'musicbrainz:server={base}/search',
                     '-M', 'musicbrainz:interval=0']
    before = len(Handler.requests)
    p = subprocess.run([madrip, 'lookup', '-d', cue, '-m', 'musicbrainz',
                        *search_server, '--search-artist', 'The Testers',
                        '--search-title', 'Noise "Café"'],
                       capture_output=True, text=True, encoding='utf-8')
    assert p.returncode == 0, p.stderr
    assert 'the search found 2 releases' in p.stderr, p.stderr
    assert '2 releases found' in p.stdout, p.stdout
    assert '1. [musicbrainz, search] The Testers & Ms. Guest' in p.stdout, \
        p.stdout
    asked = Handler.requests[before:]
    queries = [urllib.parse.parse_qs(q)['query'][0] for path, q, _, _ in asked
               if path == '/search/ws/2/release']
    assert queries == ['release:"Noise \\"Café\\"" AND artist:"The Testers"'
                       ' AND tracksmedium:3'], queries
    fetched = [path.rsplit('/', 1)[1] for path, _, _, _ in asked
               if path.startswith('/search/ws/2/release/')]
    assert fetched == ['11111111-1111-4111-8111-111111111111',
                       '55555555-5555-4555-8555-555555555555'], fetched
    # Ripped with one: --release picks it, as a search's are not exact.
    out4 = os.path.join(work, 'searched')
    p = subprocess.run([madrip, 'rip', '-q', '-d', cue, '-o', out4, '-f', 'pcm',
                        '-m', 'musicbrainz', *search_server, '--no-cover-art',
                        '--verify', 'none', '-n', '%tracknumber% - %title%',
                        '--search-title', 'Noise Café', '--release', '2'],
                       capture_output=True, text=True, encoding='utf-8')
    assert p.returncode == 0, p.stderr
    assert sorted(os.listdir(out4))[:3] == [
        '01 - First Track.pcm', '02 - Second Track.pcm',
        '03 - Third_ Track_.pcm'], os.listdir(out4)
    # No provider that can search.
    p = subprocess.run([madrip, 'lookup', '-d', cue, '-m', 'cdtext',
                        '--search-title', 'Noise Café'],
                       capture_output=True, text=True)
    assert p.returncode == 2 and 'musicbrainz can' in p.stderr, p.stderr

    # Usage errors.
    for args in (['-m', 'nope'], ['--release', '9'],
                 ['-M', 'musicbrainz:colour=red'], ['-M', 'bad']):
        p = subprocess.run([madrip, 'rip', '-d', cue, '-o', out3,
                            '--accuraterip-server', f'{base}/unknown-ar',
                        '--ctdb-server', f'{base}/unknown-ctdb',
                            *nocaa,
                            '-M', f'musicbrainz:server={base}/exact',
                            '-M', 'musicbrainz:interval=0', *args],
                           capture_output=True, text=True)
        assert p.returncode == 2, (args, p.returncode, p.stderr)

    check_enhanced_cue(madrip, cue, work, base)
    check_data_left_out(madrip, cue, work, base)
    check_hostile(test, madrip, cue, latin1, work, base)

    server.shutdown()
    shutil.rmtree(work)


if __name__ == '__main__':
    main()
