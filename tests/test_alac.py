#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""madrip's ALAC (lib/src/alac.c, enc_alac.c): exactly the samples back,
from audio of every kind and every length; read by FFmpeg and, on macOS,
by Apple's afconvert, exactly; and their ALAC files read by madrip,
exactly.  Damaged files are refused, not misread.

    test_alac.py ALAC_TOOL DISC.bin WORKDIR
"""

import math
import os
import random
import shutil
import struct
import subprocess
import sys

# Reference tools run without the test's library paths.
TOOL_ENV = {k: v for k, v in os.environ.items()
            if k not in ('LD_LIBRARY_PATH', 'DYLD_LIBRARY_PATH')}
FRAME = 4096


def pcm(samples):
    """Interleaved stereo samples as this machine's 16-bit PCM."""
    return struct.pack('=%dh' % len(samples), *samples)


def signals(disc):
    """Name, PCM: the test disc's audio, and what is hard to code."""
    rnd = random.Random(7)
    out = [('disc', disc)]
    out.append(('silence', bytes(4 * (3 * FRAME + 5))))
    out.append(('noise', pcm([rnd.randint(-32768, 32767)
                              for _ in range(2 * (2 * FRAME + 77))])))
    out.append(('extremes', pcm([(32767, -32768)[(i // 3) % 2]
                                 for i in range(2 * 9000)])))
    # Loud, quiet, then silent stretches, the channels different.
    s = []
    for i in range(5 * FRAME):
        quiet = (i // 700) % 3 == 2
        a = 0 if quiet else int(30000 * math.sin(i / 17.0))
        b = 0 if quiet else int(9000 * math.sin(i / 3.1)) + rnd.randint(-9, 9)
        s += [a, b]
    out.append(('tones', pcm(s)))
    # The same in both channels, and opposite.
    s = []
    for i in range(3 * FRAME):
        a = int(20000 * math.sin(i / 50.0))
        s += [a, a] if i < 6000 else [a, -a]
    out.append(('mono', pcm(s)))
    # Lengths around a frame's.
    for n in (0, 1, 2, 7, 8, FRAME - 1, FRAME, FRAME + 1, 2 * FRAME):
        out.append(('len%d' % n, disc[:4 * n]))
    return out


def run(cmd, expect=0):
    p = subprocess.run(cmd, capture_output=True)
    assert p.returncode == expect, (cmd, p.returncode, p.stderr)
    return p


def main():
    tool, bin_path, work = sys.argv[1:4]
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    with open(bin_path, 'rb') as f:
        disc = f.read()
    if sys.byteorder == 'big':
        disc = b''.join(disc[i + 1:i + 2] + disc[i:i + 1]
                        for i in range(0, len(disc), 2))
    disc = disc[:4 * 44100 * 4]  # four seconds
    ffmpeg = shutil.which('ffmpeg')
    afconvert = shutil.which('afconvert')

    def path(name):
        return os.path.join(work, name)

    def decode(m4a):
        raw = m4a + '.pcm'
        frames = int(run([tool, 'decode', m4a, raw]).stdout)
        with open(raw, 'rb') as f:
            data = f.read()
        assert len(data) == 4 * frames, (m4a, len(data), frames)
        return data

    def ffmpeg_decode(m4a):
        return subprocess.run(
            [ffmpeg, '-v', 'error', '-i', m4a, '-map', '0:a', '-f', 's16le'
             if sys.byteorder == 'little' else 's16be', '-'],
            check=True, capture_output=True, env=TOOL_ENV).stdout

    def afconvert_decode(m4a):
        wav = m4a + '.wav'
        subprocess.run([afconvert, '-f', 'WAVE', '-d', 'LEI16', m4a, wav],
                       check=True, env=TOOL_ENV)
        with open(wav, 'rb') as f:
            data = f.read()
        return data[data.index(b'data') + 8:]

    for name, audio in signals(disc):
        raw = path(name + '.pcm')
        with open(raw, 'wb') as f:
            f.write(audio)
        for chunk in (1000, 4096, 1):
            if chunk == 1 and len(audio) > 4 * 3 * FRAME:
                continue
            m4a = path('%s-%d.m4a' % (name, chunk))
            run([tool, 'encode', raw, m4a, str(chunk)])
            assert decode(m4a) == audio, (name, chunk)
            if chunk != 1000:
                continue
            if ffmpeg:
                assert ffmpeg_decode(m4a) == audio, (name, 'ffmpeg')
            if afconvert and audio:
                assert afconvert_decode(m4a) == audio, (name, 'afconvert')
        print(name, len(audio) // 4, 'frames:', os.path.getsize(m4a),
              'bytes')

    # Theirs, read by madrip: FFmpeg's (moov after the audio, and before),
    # and Apple's.
    raw = path('disc.pcm')
    if ffmpeg:
        for flags in ([], ['-movflags', '+faststart']):
            m4a = path('ffmpeg%s.m4a' % ('-fast' if flags else ''))
            subprocess.run([ffmpeg, '-v', 'error', '-f', 's16le'
                            if sys.byteorder == 'little' else 's16be',
                            '-ar', '44100', '-ac', '2', '-i', raw, '-c:a',
                            'alac', *flags, m4a], check=True, env=TOOL_ENV)
            assert decode(m4a) == disc, flags
        # Lossy: refused as such.
        aac = path('lossy.m4a')
        subprocess.run([ffmpeg, '-v', 'error', '-f', 's16le', '-ar', '44100',
                        '-ac', '2', '-i', raw, '-c:a', 'aac', aac],
                       check=True, env=TOOL_ENV)
        p = run([tool, 'decode', aac, aac + '.pcm'], expect=3)
        assert b'not lossless' in p.stderr, p.stderr
    if afconvert:
        wav = path('disc.wav')
        with open(wav, 'wb') as f:
            f.write(b'RIFF' + struct.pack('<I', 36 + len(disc)) + b'WAVE' +
                    b'fmt ' + struct.pack('<IHHIIHH', 16, 1, 2, 44100,
                                          44100 * 4, 4, 16) +
                    b'data' + struct.pack('<I', len(disc)) + disc)
        m4a = path('apple.m4a')
        subprocess.run([afconvert, '-f', 'm4af', '-d', 'alac', wav, m4a],
                       check=True, env=TOOL_ENV)
        assert decode(m4a) == disc, 'apple'

    # Damaged: cut short, or bits changed, in the audio (ALAC has no
    # checksum: other audio, which the rip's checksums catch, or refused)
    # or in moov (refused, or other audio); never a crash, never the
    # audio as it was but by chance.
    m4a = path('disc-1000.m4a')
    with open(m4a, 'rb') as f:
        good = f.read()
    cut = path('cut.m4a')
    with open(cut, 'wb') as f:
        f.write(good[:len(good) // 2])
    run([tool, 'decode', cut, cut + '.pcm'], expect=3)
    moov = good.index(b'moov') - 4
    rnd = random.Random(3)
    same = refused = 0
    for i in range(300):
        bad = bytearray(good)
        for _ in range(1 + i % 4):
            at = (rnd.randrange(40, moov) if i % 2
                  else rnd.randrange(moov, len(good)))
            bad[at] ^= 1 << rnd.randrange(8)
        p = path('bad.m4a')
        with open(p, 'wb') as f:
            f.write(bad)
        r = subprocess.run([tool, 'decode', p, p + '.pcm'],
                           capture_output=True)
        assert r.returncode in (0, 3), (i, r.returncode, r.stderr)
        if r.returncode == 3:
            refused += 1
        elif i % 2:  # moov's changes may be to what does not matter
            with open(p + '.pcm', 'rb') as f:
                same += f.read() == disc
    print('damaged: %d refused, %d of the audio the same, of 300' %
          (refused, same))
    assert same < 15, same

if __name__ == '__main__':
    main()
