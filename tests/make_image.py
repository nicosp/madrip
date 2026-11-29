#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Write a small CUE/BIN disc image for the tests.

Three audio tracks of deterministic noise (silence would not show swapped
or misplaced bytes), track 2 with a two-second pregap and the pre-emphasis
and copy flags, an MCN and an ISRC.  The layout here is what the tests
expect, so keep them in step.
"""

import os
import sys

SECTOR = 2352
# (start of index 1 in sectors, length in sectors)
TRACKS = [(0, 450), (450, 1050), (1500, 700)]
PREGAP_2 = 150  # index 00 of track 2, before its index 01


def msf(sector):
    return '%02d:%02d:%02d' % (sector // 4500, sector // 75 % 60, sector % 75)


def noise(n_bytes, seed=0x2545F491):
    out = bytearray(n_bytes)
    x = seed
    for i in range(n_bytes):
        x = (x * 1103515245 + 12345) & 0x7FFFFFFF
        out[i] = (x >> 16) & 0xFF
    return bytes(out)


def main():
    outdir = sys.argv[1]
    os.makedirs(outdir, exist_ok=True)
    total = TRACKS[-1][0] + TRACKS[-1][1]
    with open(os.path.join(outdir, 'disc.bin'), 'wb') as f:
        f.write(noise(total * SECTOR))

    start2 = TRACKS[1][0]
    cue = f'''CATALOG 0724384960650
FILE "disc.bin" BINARY
  TRACK 01 AUDIO
    ISRC GBAYE2600001
    INDEX 01 {msf(TRACKS[0][0])}
  TRACK 02 AUDIO
    FLAGS DCP PRE
    INDEX 00 {msf(start2 - PREGAP_2)}
    INDEX 01 {msf(start2)}
  TRACK 03 AUDIO
    INDEX 01 {msf(TRACKS[2][0])}
'''
    with open(os.path.join(outdir, 'disc.cue'), 'w', newline='\n') as f:
        f.write(cue)


if __name__ == '__main__':
    main()
