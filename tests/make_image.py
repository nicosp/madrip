#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Write a small CUE/BIN disc image for the tests.

Three audio tracks of deterministic noise (silence would not show swapped
or misplaced bytes), track 2 with a two-second pregap and the pre-emphasis
and copy flags, an MCN, an ISRC and CD-Text.  The layout here is what the
tests expect, so keep them in step.

silent.cue and silent.bin are the same disc with track 2, from its
INDEX 01, all zeros: digital silence.

htoa.cue is disc.bin with track 1's INDEX 01 at sector HTOA, so that the
audio before it is a hidden track; htoa-silent.cue and htoa-silent.bin
the same with those sectors all zeros.

enhanced.cue and enhanced.bin are the disc with a fourth track of data,
Mode 2 (CD-ROM XA) as an Enhanced CD's, its last RUN_OUT sectors Form 2:
run-out.  mixed.cue and mixed.bin are a mixed-mode disc: a Mode 1 data
track 1, then the three audio tracks, track 2's pregap before them.  The
data's sector 16 is an ISO 9660 primary volume descriptor; data_track()
gives both tracks' raw sectors and user data, which the tests compare
against.
"""

import os
import sys

SECTOR = 2352
# (start of index 1 in sectors, length in sectors)
TRACKS = [(0, 450), (450, 1050), (1500, 700)]
PREGAP_2 = 150  # index 00 of track 2, before its index 01
HTOA = 100  # track 1's INDEX 01 in htoa.cue
DATA = 300  # sectors of each data track
RUN_OUT = 2  # Form 2 sectors at the end of enhanced.cue's
MIXED_PREGAP = 150  # audio track 2's, in mixed.cue
SYNC = b'\x00' + b'\xff' * 10 + b'\x00'


def msf(sector):
    return '%02d:%02d:%02d' % (sector // 4500, sector // 75 % 60, sector % 75)


def noise(n_bytes, seed=0x2545F491):
    out = bytearray(n_bytes)
    x = seed
    for i in range(n_bytes):
        x = (x * 1103515245 + 12345) & 0x7FFFFFFF
        out[i] = (x >> 16) & 0xFF
    return bytes(out)


def bcd(n):
    return (n // 10) << 4 | n % 10


def data_track(mode, start):
    """The data track's raw sectors and its user data (Form 1 only), as
    at LSN @start."""
    raw, user = bytearray(), bytearray()
    for i in range(DATA):
        a = start + i + 150
        header = SYNC + bytes([bcd(a // 4500), bcd(a // 75 % 60),
                               bcd(a % 75), mode])
        data = noise(2048, seed=0x1000 + i)
        if i == 16:  # the primary volume descriptor
            pvd = bytearray(2048)
            pvd[0:7] = b'\x01CD001\x01'
            pvd[80:84] = (start + DATA).to_bytes(4, 'little')
            pvd[84:88] = (start + DATA).to_bytes(4, 'big')
            data = bytes(pvd)
        if mode == 1:
            sector = header + data + bytes(288)
        elif i >= DATA - RUN_OUT:  # Form 2: run-out
            sector = header + bytes([0, 0, 0x20, 0] * 2) + bytes(2328)
            data = None
        else:  # Form 1
            sector = header + bytes([0, 0, 0x08, 0] * 2) + data + bytes(280)
        assert len(sector) == SECTOR
        raw += sector
        if data is not None:
            user += data
    return bytes(raw), bytes(user)


def main():
    outdir = sys.argv[1]
    os.makedirs(outdir, exist_ok=True)
    total = TRACKS[-1][0] + TRACKS[-1][1]
    audio = noise(total * SECTOR)
    with open(os.path.join(outdir, 'disc.bin'), 'wb') as f:
        f.write(audio)
    start, length = TRACKS[1]
    with open(os.path.join(outdir, 'silent.bin'), 'wb') as f:
        f.write(audio[:start * SECTOR] + bytes(length * SECTOR) +
                audio[(start + length) * SECTOR:])

    start2 = TRACKS[1][0]
    # CD-Text: track 3 has no PERFORMER, so it takes the album's.
    cue = f'''CATALOG 0724384960650
PERFORMER "The Testers"
TITLE "Noise Caf\u00e9"
FILE "disc.bin" BINARY
  TRACK 01 AUDIO
    TITLE "First"
    PERFORMER "A. Singer"
    SONGWRITER "W. Riter"
    ISRC GBAYE2600001
    INDEX 01 {msf(TRACKS[0][0])}
  TRACK 02 AUDIO
    TITLE "Second"
    PERFORMER "The Testers"
    FLAGS DCP PRE
    INDEX 00 {msf(start2 - PREGAP_2)}
    INDEX 01 {msf(start2)}
  TRACK 03 AUDIO
    TITLE "Third"
    INDEX 01 {msf(TRACKS[2][0])}
'''
    with open(os.path.join(outdir, 'disc.cue'), 'w', newline='\n',
              encoding='utf-8') as f:
        f.write(cue)
    # The same in ISO-8859-1, as older rippers write cue sheets: libcdio
    # reads them so, and madrip must not "repair" them.
    with open(os.path.join(outdir, 'disc-latin1.cue'), 'w', newline='\n',
              encoding='iso-8859-1') as f:
        f.write(cue)
    with open(os.path.join(outdir, 'silent.cue'), 'w', newline='\n',
              encoding='utf-8') as f:
        f.write(cue.replace('FILE "disc.bin"', 'FILE "silent.bin"'))
    with open(os.path.join(outdir, 'htoa-silent.bin'), 'wb') as f:
        f.write(bytes(HTOA * SECTOR) + audio[HTOA * SECTOR:])
    hidden = cue.replace(f'    INDEX 01 {msf(TRACKS[0][0])}\n',
                         f'    INDEX 00 {msf(0)}\n'
                         f'    INDEX 01 {msf(HTOA)}\n', 1)
    assert hidden != cue
    for name, data in (('htoa', 'disc.bin'), ('htoa-silent', 'htoa-silent.bin')):
        with open(os.path.join(outdir, name + '.cue'), 'w', newline='\n',
                  encoding='utf-8') as f:
            f.write(hidden.replace('FILE "disc.bin"', f'FILE "{data}"'))

    # An Enhanced CD: the audio, then Mode 2 data.
    raw, _ = data_track(2, total)
    with open(os.path.join(outdir, 'enhanced.bin'), 'wb') as f:
        f.write(audio + raw)
    with open(os.path.join(outdir, 'enhanced.cue'), 'w', newline='\n',
              encoding='utf-8') as f:
        f.write(cue.replace('FILE "disc.bin"', 'FILE "enhanced.bin"') +
                f'  TRACK 04 MODE2/2352\n    INDEX 01 {msf(total)}\n')
    # Mixed mode: Mode 1 data first, then audio after a pregap.
    raw, _ = data_track(1, 0)
    shift = DATA + MIXED_PREGAP
    with open(os.path.join(outdir, 'mixed.bin'), 'wb') as f:
        f.write(raw + bytes(MIXED_PREGAP * SECTOR) + audio)
    lines = [f'FILE "mixed.bin" BINARY',
             '  TRACK 01 MODE1/2352', f'    INDEX 01 {msf(0)}',
             '  TRACK 02 AUDIO', f'    INDEX 00 {msf(DATA)}',
             f'    INDEX 01 {msf(shift + TRACKS[0][0])}']
    for n, (start, _) in enumerate(TRACKS[1:], 3):
        lines += [f'  TRACK {n:02d} AUDIO', f'    INDEX 01 {msf(shift + start)}']
    with open(os.path.join(outdir, 'mixed.cue'), 'w', newline='\n',
              encoding='utf-8') as f:
        f.write('\n'.join(lines) + '\n')


if __name__ == '__main__':
    main()
