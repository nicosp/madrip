# AccurateRip, the CTDB and disc IDs

AccurateRip and the CUETools database (CTDB) publish no specification.
What follows is what madrip sends, and what it takes from the answers. How
the checksums are used, and searched for other pressings, is in
[accuracy.md](../accuracy.md#verifying-against-the-databases).

Numbers in the binary files are little-endian. A **sector** is 588 stereo
samples; an **LSN** counts sectors from the disc's sector 0, and an
**offset** is the LSN plus 150.

## AccurateRip

Site: <https://www.accuraterip.com>. Code: `lib/src/accuraterip.c`,
`checksum.c`.

A disc is looked up at

```
SERVER/accuraterip/A/B/C/dBAR-NNN-IIIIIIII-JJJJJJJJ-KKKKKKKK.bin
```

- `NNN`: the number of audio tracks, in decimal;
- `IIIIIIII`, `JJJJJJJJ`, `KKKKKKKK`: disc ID 1, disc ID 2 and the CDDB
  ID ([below](#disc-ids)), in lower-case hexadecimal;
- `A`, `B`, `C`: disc ID 1's last, second-last and third-last hexadecimal
  digits.

A 404 means the disc is not known. The answer is a list of pressings, to
its end:

| Bytes | What |
|---|---|
| 1 | Number of tracks |
| 4, 4, 4 | Disc ID 1, disc ID 2, CDDB ID |
| for each track: 1 | Confidence: how many rips gave the checksum |
| 4 | The track's checksum, v1 or v2: it does not say which |
| 4 | The checksum of the track's sector 450, for finding a drive's offset |

**The checksums.** A stereo sample is a 32-bit word, left in the low half,
multiplied by its place in the track, from 1. **v1** is the sum of the
products' low 32 bits. **v2** is v1 plus the sum of their high 32 bits.
All sums are modulo 2^32. The first track leaves out its first 5 sectors,
less one sample, and the last track its last 5. Sector 450's checksum is
computed as v1, over that sector alone, its places 1 to 588.

**Drives' read offsets** are in `SERVER/accuraterip/DriveOffsets.bin`, a
list of 69-byte records: a signed 16-bit offset in samples, the drive's
name in 33 bytes (`VENDOR   - MODEL`), a 32-bit number of submissions, and
30 bytes not used.

madrip submits nothing to AccurateRip.

## The CUETools database

Site: <http://cue.tools/wiki/CUETools_Database>. Its reference is
CUETools' code: `CUETools.CTDB`, `CUETools.CDImage` and
`CUETools.AccurateRip` in
[gchudov/cuetools.net](https://github.com/gchudov/cuetools.net). Code:
`lib/src/ctdb.c`, `ctdbfix.c`.

A disc is looked up at

```
SERVER/lookup2.php?version=3&ctdb=1&fuzzy=0&metadata=none&toc=TOC
```

`TOC` is each track's LSN, a `-` before a data track's, then the lead-out's,
joined by `:` (`0:13530:-266726:327374`). `madrip repair` asks with
`fuzzy=1`, for the entries of TOCs near enough to this one too. A 404 means
the disc is not known. The answer is XML, an `entry` for each set of
checksums, of which madrip uses these attributes:

| Attribute | What |
|---|---|
| `confidence` | How many rips gave these checksums |
| `trackcrcs` | A hexadecimal CRC-32 for each audio track |
| `crc32` | The CRC-32 of the disc's audio, less its ends |
| `toc` | The entry's own |
| `id` | The entry's number, for messages |
| `stride`, `npar` | The shape of the parity data |
| `syndrome` | The parity data's first column, in base64, for finding the entry's offset |
| `hasparity` | Where the parity data is |

**The checksums** are zlib's CRC-32 of the samples as they are on the disc.
The first track leaves out the audio's first 10 sectors, and the last track
its last 10 and what is over a multiple of 10.

**The parity data** is Reed-Solomon syndromes over GF(2^16). The comment
that begins `lib/src/ctdbfix.c` has the arithmetic, and
[accuracy.md](../accuracy.md#correcting-a-finished-rip-madrip-repair) what
it can correct.

madrip submits nothing to the CTDB.

## Disc IDs

Code: `lib/src/discid.c`. The **audio session** is the disc from its first
audio track to the last before a data track or the lead-out. It ends, on an
Enhanced CD, before the gap of 11,400 sectors.

| ID | Specified in | Of |
|---|---|---|
| MusicBrainz | [Disc ID Calculation](https://musicbrainz.org/doc/Disc_ID_Calculation), as libdiscid has it | The audio session, and a data track before it |
| freedb (CDDB) | None now published by its makers; [described on Wikipedia](https://en.wikipedia.org/wiki/CDDB#Example_calculation_of_a_CDDB1_(FreeDB)_disc_ID) | All tracks, and the disc's lead-out |
| AccurateRip | None: below | The audio tracks |
| CTDB | The `TOC` above | All tracks |

**freedb's** is 32 bits: the sum of the decimal digits of each track's
offset in whole seconds, modulo 255, in the top 8; the seconds from the
first track to the lead-out, in the next 16; the number of tracks, in the
last 8.

**AccurateRip's** two, modulo 2^32, with the audio tracks numbered `n` from
1 to `N`:

- disc ID 1: the sum of the tracks' LSNs, and the lead-out's;
- disc ID 2: the sum of each track's LSN times `n`, an LSN of 0 taken as 1,
  and the lead-out's times `N + 1`.

With them goes the freedb ID. Programs differ over an Enhanced CD, so
madrip has both: the IDs with the disc's lead-out, as EAC, and the IDs with
the audio session's end.
