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
data holds an ISO 9660 file system (iso9660()): Joliet, Rock Ridge with a
continuation area, El Torito, a directory in the root, its addresses
counting from the disc's start as a later session's do.  data_track()
gives both tracks' raw sectors and user data, which the tests compare
against: an ISO's addresses counted from the track are those of the
same file system at LSN 0.

subchannel.toc and subchannel.bin are a cdrdao image with raw P-W
sub-channel data after each sector (cdrdao read-cd --read-subchan
rw_raw), as a drive gives it: SUB_TRACKS, its Q frames giving each
sector's track, index and position, track 3 pre-emphasised in Q only
(the TOC says it is not), index points after INDEX 01 at SUB_INDEXES, an
MCN frame every SUB_MCN sectors, and the frames at SUB_DAMAGED with a bad
CRC.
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
# (INDEX 00, INDEX 01, end) of each track of subchannel.toc: track 2 with
# a two-second pregap, track 3 with an odd one of 33 frames.
SUB_TRACKS = [(0, 0, 300), (300, 450, 1467), (1467, 1500, 2200)]
SUB_MCN = 97  # every 97th sector's Q frame is the MCN's
# The last of each pregap, and before each of track 2's index points.
SUB_DAMAGED = (449, 1499, 899, 1199)
# Index points after INDEX 01, by track number: their first sectors.
SUB_INDEXES = {2: (900, 1200), 3: (2000,)}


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


def both16(v):
    return v.to_bytes(2, 'little') + v.to_bytes(2, 'big')


def both32(v):
    return v.to_bytes(4, 'little') + v.to_bytes(4, 'big')


def record(extent, size, name, directory=False, su=b''):
    """An ISO 9660 directory record."""
    pad = b'' if len(name) % 2 else b'\0'
    body = (b'\0' + both32(extent) + both32(size) + bytes(7) +
            bytes([2 if directory else 0, 0, 0]) + both16(1) +
            bytes([len(name)]) + name + pad + su)
    if (len(body) + 1) % 2:
        body += b'\0'
    return bytes([len(body) + 1]) + body


def sector(*records):
    data = b''.join(records)
    assert len(data) <= 2048
    return data + bytes(2048 - len(data))


def iso9660(base, rr_name=b'a.text'):
    """The file system's sectors by index in the track, its addresses
    counting from @base: the track's start, or 0; A.TXT's Rock Ridge name
    @rr_name."""
    A = lambda i: base + i  # noqa: E731
    PVD, SVD, BOOT, TERM = 16, 17, 18, 19
    LPT, MPT, JLPT, JMPT = 20, 21, 22, 23
    ROOT, DIR, JROOT, JDIR = 24, 25, 26, 27
    CONT, FILE_A, FILE_B, CATALOG, IMAGE = 28, 29, 30, 32, 33
    s = {}
    # Rock Ridge: SP in the root's ".", a CE to a continuation area.
    sp = b'SP' + bytes([7, 1, 0xBE, 0xEF, 0])
    sp += b'ER' + bytes([8 + 10, 1, 10, 0, 0, 1]) + b'RRIP_1991A'
    cont = b'NM' + bytes([5 + len(rr_name), 1, 0]) + rr_name + \
        b'ST' + bytes([4, 1])
    ce = b'CE' + bytes([28, 1]) + both32(A(CONT)) + both32(0) + \
        both32(len(cont))
    def px(mode):  # every record has Rock Ridge's POSIX attributes
        return (b'PX' + bytes([44, 1]) + both32(mode) + both32(1) +
                both32(0) + both32(0) + both32(0))
    d, f = px(0o40555), px(0o100444)
    s[ROOT] = sector(record(A(ROOT), 2048, b'\0', True, sp + d),
                     record(A(ROOT), 2048, b'\1', True, d),
                     record(A(FILE_A), 2048, b'A.TXT;1', su=f + ce),
                     record(A(DIR), 2048, b'DIR', True, d))
    s[DIR] = sector(record(A(DIR), 2048, b'\0', True, d),
                    record(A(ROOT), 2048, b'\1', True, d),
                    record(A(FILE_B), 4096, b'B.TXT;1', su=f))
    j = lambda t: t.encode('utf-16-be')  # noqa: E731
    s[JROOT] = sector(record(A(JROOT), 2048, b'\0', True),
                      record(A(JROOT), 2048, b'\1', True),
                      record(A(FILE_A), 2048, j('a.txt')),
                      record(A(JDIR), 2048, j('dir'), True))
    s[JDIR] = sector(record(A(JDIR), 2048, b'\0', True),
                     record(A(JROOT), 2048, b'\1', True),
                     record(A(FILE_B), 4096, j('b.txt')))
    s[CONT] = sector(cont)

    def path_table(root, sub, big, name):
        e = 'big' if big else 'little'
        return (bytes([1, 0]) + A(root).to_bytes(4, e) +
                (1).to_bytes(2, e) + b'\0\0' +
                bytes([len(name), 0]) + A(sub).to_bytes(4, e) +
                (1).to_bytes(2, e) + name + (b'\0' if len(name) % 2 else b''))
    size = len(path_table(ROOT, DIR, False, b'DIR'))
    s[LPT] = sector(path_table(ROOT, DIR, False, b'DIR'))
    s[MPT] = sector(path_table(ROOT, DIR, True, b'DIR'))
    s[JLPT] = sector(path_table(JROOT, JDIR, False, j('dir')))
    s[JMPT] = sector(path_table(JROOT, JDIR, True, j('dir')))
    jsize = len(path_table(JROOT, JDIR, False, j('dir')))

    def descriptor(kind, lpt, mpt, root, psize, escape=b''):
        d = bytearray(2048)
        d[0:7] = bytes([kind]) + b'CD001\x01'
        d[40:72] = b'MADRIP TEST'.ljust(32)
        d[80:88] = both32(base + DATA)
        d[88:88 + len(escape)] = escape
        d[120:124] = both16(1)
        d[124:128] = both16(1)
        d[128:132] = both16(2048)
        d[132:140] = both32(psize)
        d[140:144] = A(lpt).to_bytes(4, 'little')
        d[148:152] = A(mpt).to_bytes(4, 'big')
        d[156:190] = record(A(root), 2048, b'\0', True)
        d[881] = 1
        return bytes(d)
    s[PVD] = descriptor(1, LPT, MPT, ROOT, size)
    s[SVD] = descriptor(2, JLPT, JMPT, JROOT, jsize, b'%/E')
    boot = bytearray(2048)
    boot[0:7] = b'\0CD001\x01'
    boot[7:30] = b'EL TORITO SPECIFICATION'
    boot[71:75] = A(CATALOG).to_bytes(4, 'little')
    s[BOOT] = bytes(boot)
    s[TERM] = sector(b'\xffCD001\x01')
    cat = bytearray(2048)
    cat[0] = 1
    cat[30:32] = b'\x55\xaa'
    words = sum(int.from_bytes(cat[k:k + 2], 'little') for k in range(0, 32, 2))
    cat[28:30] = ((-words) & 0xFFFF).to_bytes(2, 'little')
    cat[32] = 0x88
    cat[38:40] = (4).to_bytes(2, 'little')
    cat[40:44] = A(IMAGE).to_bytes(4, 'little')
    s[CATALOG] = bytes(cat)
    return s


def edc(data):
    """CD-ROM's EDC (ECMA-130): CRC-32 of polynomial 0x8001801B,
    reflected, from 0, not inverted."""
    e = 0
    for b in data:
        e ^= b
        for _ in range(8):
            e = (e >> 1) ^ (0xD8018001 if e & 1 else 0)
    return e


def with_edc(sector):
    """@sector with its EDC: Mode 1's over 0-2063, Form 1's over 16-2071;
    Form 2 run-out keeps 0, none."""
    s = bytearray(sector)
    if s[15] == 1:
        s[2064:2068] = edc(s[0:2064]).to_bytes(4, 'little')
    elif not s[18] & 0x20:
        s[2072:2076] = edc(s[16:2072]).to_bytes(4, 'little')
    return bytes(s)


HFS_SECTOR = 200  # hybrid-hfs.cue's HFS volume header, in its data track


def data_track(mode, start, base=None, hfs=False):
    """The data track's raw sectors and its user data (Form 1 only), as
    at LSN @start, its file system's addresses counting from @base (by
    default @start, as on a disc); with @hfs, an Apple partition map in
    its first sector, as a Mac hybrid's: True, its signatures alone;
    'volume', a map whose Apple_HFS partition has its volume header
    (HFS's "BD") where the map says, counting from the track, as Toast
    made them."""
    fs = iso9660(start if base is None else base)
    if hfs:
        first = bytearray(noise(2048, seed=0x1000))
        first[0:2], first[512:514] = b'ER', b'PM'
        if hfs == 'volume':
            # 512-byte blocks: the map itself (1 and 2), then HFS.
            part = HFS_SECTOR * 4  # its volume header 1024 bytes in
            for block, (kind, at, size) in enumerate(
                    ((b'Apple_partition_map', 1, 2),
                     (b'Apple_HFS', part, 40 * 4)), 1):
                e = bytearray(512)
                e[0:2] = b'PM'
                e[4:8] = (2).to_bytes(4, 'big')
                e[8:12] = at.to_bytes(4, 'big')
                e[12:16] = size.to_bytes(4, 'big')
                e[16:16 + 7] = b'Testers'
                e[48:48 + len(kind)] = kind
                first[512 * block:512 * (block + 1)] = e
            header = bytearray(noise(2048, seed=0x2000))
            header[1024:1026] = b'BD'
            header[1024 + 36] = 7
            header[1024 + 37:1024 + 44] = b'Testers'
            fs[HFS_SECTOR] = bytes(header)
        fs[0] = bytes(first)
    raw, user = bytearray(), bytearray()
    for i in range(DATA):
        a = start + i + 150
        header = SYNC + bytes([bcd(a // 4500), bcd(a // 75 % 60),
                               bcd(a % 75), mode])
        data = fs.get(i) or noise(2048, seed=0x1000 + i)
        if mode == 1:
            sector = header + data + bytes(288)
        elif i >= DATA - RUN_OUT:  # Form 2: run-out
            sector = header + bytes([0, 0, 0x20, 0] * 2) + bytes(2328)
            data = None
        else:  # Form 1
            sector = header + bytes([0, 0, 0x08, 0] * 2) + data + bytes(280)
        assert len(sector) == SECTOR
        raw += with_edc(sector)
        if data is not None:
            user += data
    return bytes(raw), bytes(user)


def crc16(data):
    crc = 0
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021 if crc & 0x8000 else crc << 1) & 0xFFFF
    return crc


def bcd_msf(frames):
    return bytes([bcd(frames // 4500), bcd(frames // 75 % 60),
                  bcd(frames % 75)])


def q_frame(lsn):
    """The Q sub-channel frame of @lsn on subchannel.toc's disc."""
    for number, (index0, index1, end) in enumerate(SUB_TRACKS, 1):
        if index0 <= lsn < end:
            break
    if lsn % SUB_MCN == SUB_MCN - 1:
        # ADR 2: the MCN, in BCD, and the frame within the second.
        q = bytes([0x02]) + bytes.fromhex('07243849606500') + \
            bytes([0, bcd(lsn % 75)])
    else:
        control = 1 if number == 3 else 0  # pre-emphasis, in Q only
        index = 0 if lsn < index1 else \
            1 + sum(lsn >= i for i in SUB_INDEXES.get(number, ()))
        rel = index1 - lsn if index == 0 else lsn - index1
        q = bytes([control << 4 | 1, bcd(number), index]) + bcd_msf(rel) + \
            b'\0' + bcd_msf(lsn + 150)
    crc = (~crc16(q)) & 0xFFFF
    if lsn in SUB_DAMAGED:
        crc ^= 0x0101
    return q + crc.to_bytes(2, 'big')


def raw_pw(lsn, pause):
    """Raw P-W: Q in bit 6 of each of the 96 bytes, P (a pause) in bit 7."""
    q = q_frame(lsn)
    out = bytearray(96)
    for i in range(96):
        bit = (q[i // 8] >> (7 - i % 8)) & 1
        out[i] = (0x80 if pause else 0) | bit << 6
    return bytes(out)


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

    # A cdrdao image with raw P-W sub-channel data.
    sub_audio = noise(SUB_TRACKS[-1][2] * SECTOR, seed=0x5EED)
    with open(os.path.join(outdir, 'subchannel.bin'), 'wb') as f:
        for lsn in range(SUB_TRACKS[-1][2]):
            pause = any(i0 <= lsn < i1 for i0, i1, _ in SUB_TRACKS)
            f.write(sub_audio[lsn * SECTOR:(lsn + 1) * SECTOR] +
                    raw_pw(lsn, pause))
    toc = ['CD_DA', 'CATALOG "0724384960650"']
    for index0, index1, end in SUB_TRACKS:
        toc += ['', 'TRACK AUDIO RW_RAW', 'NO COPY', 'NO PRE_EMPHASIS',
                'TWO_CHANNEL_AUDIO',
                f'DATAFILE "subchannel.bin" #{index0 * (SECTOR + 96)} '
                f'{msf(end - index0)}']
        if index1 > index0:
            toc.append(f'START {msf(index1 - index0)}')
    with open(os.path.join(outdir, 'subchannel.toc'), 'w', newline='\n',
              encoding='utf-8') as f:
        f.write('\n'.join(toc) + '\n')

    # File systems alone, for test_iso: as at LSN 0; counting from LSN
    # 1000; the same with its root directory broken; and with a Rock Ridge
    # name that would climb out of a directory.
    def iso(fs):
        return b''.join(fs.get(i) or noise(2048, seed=0x1000 + i)
                        for i in range(DATA))
    files = {'plain.iso': iso(iso9660(0)), 'absolute.iso': iso(iso9660(1000)),
             'evil.iso': iso(iso9660(0, b'../../escape'))}
    broken = bytearray(files['absolute.iso'])
    broken[24 * 2048 + 182] = 3  # A.TXT's record, too short
    files['broken.iso'] = bytes(broken)
    for name, data in files.items():
        with open(os.path.join(outdir, name), 'wb') as f:
            f.write(data)

    # An Enhanced CD: the audio, then Mode 2 data.
    raw, _ = data_track(2, total)
    with open(os.path.join(outdir, 'enhanced.bin'), 'wb') as f:
        f.write(audio + raw)
    with open(os.path.join(outdir, 'enhanced.cue'), 'w', newline='\n',
              encoding='utf-8') as f:
        f.write(cue.replace('FILE "disc.bin"', 'FILE "enhanced.bin"') +
                f'  TRACK 04 MODE2/2352\n    INDEX 01 {msf(total)}\n')
    # The same, misread: a byte of one data sector's user data wrong, so
    # that its EDC does not match.
    bad = bytearray(audio + raw)
    bad[len(audio) + 5 * SECTOR + 100] ^= 0x40
    with open(os.path.join(outdir, 'misread.bin'), 'wb') as f:
        f.write(bytes(bad))
    with open(os.path.join(outdir, 'misread.cue'), 'w', newline='\n',
              encoding='utf-8') as f:
        f.write(cue.replace('FILE "disc.bin"', 'FILE "misread.bin"') +
                f'  TRACK 04 MODE2/2352\n    INDEX 01 {msf(total)}\n')
    # The same, a Mac hybrid: HFS beside the ISO 9660.
    raw, _ = data_track(2, total, hfs=True)
    with open(os.path.join(outdir, 'hybrid.bin'), 'wb') as f:
        f.write(audio + raw)
    with open(os.path.join(outdir, 'hybrid.cue'), 'w', newline='\n',
              encoding='utf-8') as f:
        f.write(cue.replace('FILE "disc.bin"', 'FILE "hybrid.bin"') +
                f'  TRACK 04 MODE2/2352\n    INDEX 01 {msf(total)}\n')
    # A Mac hybrid as Toast made them: its HFS volume where its map says.
    raw, _ = data_track(2, total, hfs='volume')
    with open(os.path.join(outdir, 'hybrid-hfs.bin'), 'wb') as f:
        f.write(audio + raw)
    with open(os.path.join(outdir, 'hybrid-hfs.cue'), 'w', newline='\n',
              encoding='utf-8') as f:
        f.write(cue.replace('FILE "disc.bin"', 'FILE "hybrid-hfs.bin"') +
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
