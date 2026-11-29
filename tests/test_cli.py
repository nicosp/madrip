#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The madrip CLI against the test image: test_cli.py MADRIP DISC.cue
DISC.bin WORKDIR."""

import os
import shutil
import struct
import subprocess
import sys

SECTOR = 2352
TRACKS = {1: (0, 450), 2: (450, 1050), 3: (1500, 700)}


def run(madrip, *args, expect=0):
    p = subprocess.run([madrip, *args], capture_output=True)
    if p.returncode != expect:
        sys.exit(f'madrip {" ".join(args)}: exit {p.returncode}, wanted '
                 f'{expect}\n{p.stderr.decode(errors="replace")}')
    return p


def main():
    madrip, cue, bin_path, work = sys.argv[1:5]
    with open(bin_path, 'rb') as f:
        disc = f.read()

    def track_bytes(n):
        start, length = TRACKS[n]
        return disc[start * SECTOR:(start + length) * SECTOR]

    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)

    toc = run(madrip, 'toc', '-d', cue).stdout.decode()
    assert 'MCN: 0724384960650' in toc, toc
    assert 'GBAYE2600001' in toc, toc
    assert '2200' in toc, toc

    # Raw PCM files: the audio exactly as on the disc.
    run(madrip, 'rip', '-q', '-d', cue, '-f', 'pcm', '-o', work)
    for n in TRACKS:
        with open(os.path.join(work, f'track{n:02d}.pcm'), 'rb') as f:
            assert f.read() == track_bytes(n), f'track {n} PCM differs'

    # Raw PCM on standard output, several tracks back to back.
    out = run(madrip, 'rip', '-q', '-d', cue, '-t', '2-3', '-f', 'pcm',
              '-o', '-').stdout
    assert out == track_bytes(2) + track_bytes(3), 'stdout PCM differs'

    # WAV: a 44-byte header, then the same audio.
    run(madrip, 'rip', '-q', '-d', cue, '-t', '1', '-o', work)
    with open(os.path.join(work, 'track01.wav'), 'rb') as f:
        wav = f.read()
    riff, size, wave, fmt = struct.unpack('<4sI4s4s', wav[:16])
    assert (riff, wave, fmt) == (b'RIFF', b'WAVE', b'fmt '), wav[:16]
    assert size == len(wav) - 8
    channels, rate, bits = struct.unpack('<HI', wav[22:28]) + \
        struct.unpack('<H', wav[34:36])
    assert (channels, rate, bits) == (2, 44100, 16)
    assert wav[36:40] == b'data'
    assert wav[44:] == track_bytes(1), 'WAV audio differs'

    # With paranoia too.
    run(madrip, 'rip', '-q', '-d', cue, '-t', '3', '-f', 'pcm', '-p', 'full',
        '-o', work)
    with open(os.path.join(work, 'track03.pcm'), 'rb') as f:
        assert f.read() == track_bytes(3), 'paranoia PCM differs'

    # Usage errors.
    run(madrip, 'rip', '-d', cue, '-t', '4', expect=2)
    run(madrip, 'rip', '-d', cue, '-t', 'x', expect=2)
    run(madrip, 'rip', '-d', cue, '-o', '-', expect=2)  # WAV, three tracks
    run(madrip, 'frobnicate', expect=2)
    run(madrip, 'toc', '-d', os.path.join(work, 'missing.cue'), expect=1)

    shutil.rmtree(work)


if __name__ == '__main__':
    main()
