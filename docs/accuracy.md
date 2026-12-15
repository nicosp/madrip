# How madrip reads, checks and corrects audio

This page describes every method madrip uses to get a disc's audio right
and to say how sure it is: how it reads, what each read corrects, how a
track is checked against other people's rips, and how a finished rip is
checked and repaired later. The [guide](guide.md) says how to use them;
this page says what they do.

In short, for each track:

1. The drive's **read offset** is corrected, so the samples are where the
   disc has them.
2. The track is **read**, plainly or with libcdio-paranoia, in one pass
   over the whole disc.
3. Its checksums are compared with **AccurateRip's** and the **CTDB's**
   rips, other pressings' included. A match verifies it.
4. A track they do not vouch for is read again after that pass by its
   **secure reads**, until enough reads agree.
5. Later, `madrip verify` checks the files against the log and the
   databases, and `madrip repair` can **correct** a damaged rip from the
   CTDB's error-correction data.

Before any of this, the drive corrects what it can itself: CD audio
carries the Red Book's cross-interleaved Reed-Solomon code (CIRC), which
the drive decodes, and where that fails a drive may hide the error by
interpolating, without saying so. Everything below works on what the
drive returns.

## The read offset

Drives return a track's samples a fixed number of samples early or late:
their read offset. madrip shifts every read by it, so that the files hold
the samples the disc has, as AccurateRip and the CTDB expect. It takes the
offset, in this order, from:

1. `--offset N`, given.
2. The drive's own setting in the configuration file.
3. AccurateRip's list of drives (`DriveOffsets.bin`), by the drive's
   vendor and model, with how many people submitted it.
4. The disc itself, when AccurateRip knows it: madrip reads around sector
   450 of up to four tracks and looks, within ±5880 samples (10
   sectors), for the offset at which AccurateRip's offset-finding checksum of
   that sector matches. The offset most tracks agree on is taken; when
   other pressings give other offsets just as often, the log says so and
   another disc tells them apart.
5. Otherwise 0, with a warning that AccurateRip will not match.

Where the shifted read reaches before the disc's first sector or past its
last, which a drive cannot read, madrip fills in digital silence, as
AccurateRip's checksums expect.

## Reading

### Plain reads, and C2 error pointers

A plain read asks the drive for the sectors with the MMC READ CD command,
26 sectors (64 KiB) at a time unless the drive takes fewer, and keeps
what it returns. It corrects nothing beyond what the drive did.

Where the drive supports them, plain reads ask for **C2 error pointers**:
294 bytes per sector, one bit per audio byte, set where the drive found an
error its CIRC decoding could not correct (24 sectors per command, as the
pointers make each sector 2646 bytes). A sector with any bit set is
counted. A flag means the drive erred, so madrip does not keep that read
as it is: the track is read again (see below). No flag proves nothing:
drives differ in how well they report, and some report nothing.

### libcdio-paranoia

Paranoia (`--paranoia`, `[drive] paranoia`) is libcdio-paranoia, the
cdparanoia algorithm. It reads overlapping stretches of the track,
lines them up with each other by their content, and accepts a stretch
only when reads agree. That corrects:

- **Jitter**: a drive that starts a read a few bytes early or late,
  which plain reads would leave as a misplaced or repeated stretch.
  Matching the overlaps puts each stretch where it belongs.
- **Dropped and duplicated bytes**, counted as *fixups* in the log.
- **Drift**: the drive's position wandering during a read, counted as
  *drift*.
- **Read errors**: a read the drive fails is retried, up to `--retries`
  times per sector (20 by default).

Where a sector cannot be read the same twice within the retries, paranoia
gives up on it and **skips** it; a track with skipped sectors is reported
as not exact (exit status 3). madrip's levels:

| Level | libcdio-paranoia mode | Does |
|---|---|---|
| `off` | none | plain reads |
| `overlap` | `PARANOIA_MODE_OVERLAP` | overlap matching only (jitter) |
| `full` | `PARANOIA_MODE_FULL` without `NEVERSKIP` | overlap matching and verification, scratch repair, retries, then a skip |

`full` is the default for drives; disc images, which read the same each
time, are read with `off`.

**Paranoia and the drive's cache.** Paranoia's checks read a stretch again
right after reading it. A drive that keeps audio in its cache answers the
second read from there, so the check compares a copy with itself, not the
disc. Paranoia notices some of these (a seek back that took no time) and
madrip reports them as *cache* warnings, but its one seek does not empty a
cache of several segments: on an Optiarc AD-7740H, about 22 sectors at
each of its 1200-sector block joins were checked against the cache, and
paranoia warned for few of them. Its warnings are not false alarms: on
that drive every one was a read answered in 2 ms, where reads from the
disc took 67 to 217. Paranoia's model of the cache is one stretch of
1200 sectors; drives that keep several segments, as that one does,
defeat it whatever its size. This is why madrip does not count
paranoia's agreement as verification.

### Plain first

With `--plain-first` (the default, `[drive] plain-first`), a track
AccurateRip or the CTDB knows is read plainly first, which is fast: their
rips check it. If they vouch for it and C2 flags nothing, that read is
kept. Otherwise its CRC32 is kept, its samples are not, and the track is
read again by its secure reads. With `--secure-read re-read` (the
default) every track's first read is plain, a track no database knows
included; with `--secure-read paranoia`, a track no database knows is
read with paranoia from the start.

### Secure reads

A track whose first read no database vouches for is read again **after
the whole disc's first pass** (`--secure-read`, `--passes`;
`[drive] secure-read`, `[drive] passes`). The first pass's CRC32 counts
as one read. Two algorithms:

- **`paranoia`**: the track is read with paranoia. With one
  pass (paranoia's default), its first paranoia read is kept. With more,
  reads are made until that many give the same CRC32, the kept read being
  paranoia's.
- **`re-read`** (the default): the track is read plainly again, as EAC's Test & Copy
  reads it twice, and the reads compared **sector by sector**. With two
  passes (re-read's default) each sector must read alike twice.

**Paranoia's rules**, after each read:

1. A read counts unless it is a plain one C2 flagged.
2. If the last read is paranoia's and its CRC32 is given by at least
   `--passes` reads that count (a plain first read adds its agreement),
   it is kept.
3. Otherwise the track is read again, up to twice `--passes` reads in
   all.
4. If no CRC32 reaches `--passes` within them, the last read is kept and
   the track reported as **not exact** (exit status 3).

An example, with `--passes 4`: three reads alike and one different is not
enough, so a fifth read is made; if it agrees, four of five agree and it
is kept, the log listing all five and saying one differed. If not, reads
go on to eight.

**Re-read's rules.** Each sector of the track (588 samples of it as read,
offset-corrected) is compared by its CRC32, and needs `--passes` reads
that give it alike:

1. The first pass keeps each sector's CRC32 and whether C2 flagged it,
   not its audio.
2. The second read, after the disc's first pass, reads the whole track
   to a file again. Sectors whose two reads agree, neither flagged, are
   settled (with two passes).
3. Each later round reads again only the sectors not yet settled,
   stretches less than 64 sectors apart read as one (cheaper than a
   seek), and keeps the audio of each value read that the file does not
   have. A sector settles when `--passes` of its reads give it alike.
4. A read C2 flagged does not count: the drive says it erred there.
5. A sector not settled within twice `--passes` reads is read once with
   paranoia, whose audio is kept for it.
6. The settled sectors whose value is not the file's, and paranoia's,
   are written over the file, and the track's checksums computed again
   from it.

So a scratch that misreads twenty sectors of a four-minute track costs a
few re-reads of those twenty sectors, not another read of the track. The
log says how many sectors differed, how many were read again in how many
rounds, and how many needed paranoia. An example, two passes, a sector
read wrong its first two times and right after: its first and second
reads differ, the third agrees with neither and keeps its audio, the
fourth agrees with the third, and that value is written over the file.

**A first read shifted.** When most of a track's sectors differ, madrip
checks whether its first read was the audio kept, all of it, shifted:
five of its sectors, spread over the track, each matching the kept audio
at one shift only within 5 sectors less a sample, the same for all. The
log then says so ("First read: +6 samples off the reads kept") rather
than leaving it to look like a damaged disc. A drive that loses its place
does it; so may a CD-R written track at a time, whose track joins a drive
may frame otherwise when it reads across them than when it seeks: on one
such disc an Optiarc AD-7740H's reads across a join came out 6 samples
later than every read that sought there, from that join to the disc's
end. The reads kept are the ones that agree, which are what seeking
gives.

**Spacing, and checking the cache.** Doing the reads after the whole
disc, in rounds over all the tracks still to be read, puts the rest of
the disc between two reads of a track. When less than a minute of audio
(4500 sectors) was read since a track's last read, as for the disc's last
track or a track read again alone, madrip first reads other audio, from
the far end of the disc, up to that minute, and discards it.

That is not always enough. How long a drive keeps what it read is not
its buffer's size, and is not fixed: an Optiarc AD-7740H, with a 1 MB
(445-sector) buffer by its makers' figures, once kept a sector through
4096 sectors read elsewhere, and another time let it go within 512;
libcdio-paranoia's own cache analysis gave up on it, as it keeps
several segments. So before each read again, madrip times a read of one
sector, the one just before the sectors to be read (the track's first,
at its start): a drive that must seek takes tens of milliseconds, one
that answers from its cache under 6 (libcdio-paranoia's threshold). If it
was the cache's, a minute more of other audio is read and the sector
before that tried, up to three times; then the log says a read may have
been the cache's. The log counts the times the drive answered from its
cache. Disc images have no cache, so none of this is done for them.

**What agreement means.** Reads that agree say the drive returned the
same audio each time, not that it is right: a drive that conceals an
unreadable stretch by interpolation may conceal it the same way twice. C2
pointers catch much of that on drives that give them. madrip never counts
agreeing reads as verification; only the databases verify.

Each read goes to a temporary file beside the track's files
(`NAME.NN.madrip-read1` or `2`), and only the kept one is encoded. A
rip removes those a stopped rip left behind: a track's own, and any in its
directory unchanged for ten minutes.

## Verifying against the databases

### AccurateRip

AccurateRip holds, for each pressing of a disc, a checksum of each track
from many people's rips, with how many gave it (its confidence). madrip
computes them while reading: each stereo frame is a 32-bit
little-endian word (left in the low half) multiplied by its position in
the track, from 1; **v1** sums the low 32 bits of the products, **v2**
adds their high 32 bits too. The first track leaves out its first 5
sectors' frames and the last track its last 5, which drives with an
offset cannot read. A match of v1 or v2 with the database verifies the
track.

### The CUETools database (CTDB)

The CTDB holds, for each set of rips of a disc, a CRC-32 (zlib's) of each
track, with how many rips gave it. Its window leaves out the first 10
sectors of the disc's audio and a stretch at its end, as CUETools
computes it. A match verifies the track.

An entry keeps the offset of the rip that made it, and rips read with
another offset add to it all the same: most of a disc's rips may match
this one only with its samples shifted. madrip counts, as CUETools does,
every entry the track matches within 5 sectors less a sample either way
(below), unshifted included; the log says how many of the rips matched
unshifted, and how many at the shift most of the others matched at
("confidence 6 of 10 (1 at this offset, 5 at +682 samples)"; any left
over "at others").

### Other pressings

A disc pressed again often has its audio a few hundred samples earlier
or later; the databases hold those rips too, which match this rip only
with its samples shifted. AccurateRip's are looked for when none of its
rips matches unshifted; the CTDB's are always counted, as above. madrip, as CUETools and EAC do, looks for a
match within 5 sectors less a sample either way, without reading again:
it keeps the samples at each end of the track (and reads a few sectors
past them) and moves the checksums one sample at a time.
AccurateRip's v1 checksum moves by its own algebra (its weighted sum
`S(k)` and plain sum `T(k)` step to `S(k+1)` and `T(k+1)` from the
samples entering and leaving); v2's high halves do not, so the search
matches by v1 alone. Newer rippers submit v2, though, and a disc's
AccurateRip rips may all be v2: a CD-R written with its burner's offset
is the common case. So when no v1 rip matches at any shift, madrip
finds where AccurateRip's pressings are, and checks its v1 and v2 rips
there, taking the track's samples once more (the read it still holds;
`madrip verify` reads the files a second time). Where they are: each
pressing's rips also give a checksum of the track's sector 450 (1 to
588 times its samples, as v1), which AccurateRip keeps for finding a
drive's offset; madrip keeps the samples around that sector as it reads
and finds the shifts, within 5 sectors either way, at which it matches.
A track shorter than 451 sectors has no sector 450, and some old rips
give none; the shift the CTDB's rips matched at, if they did, is tried
as well. The CTDB's CRC-32
moves by CRC-32's algebra (zlib's `crc32_combine`). For AccurateRip the
log gives the shift and how many rips matched.

### Order, and contradiction

`--verify` lists the methods (AccurateRip, then the CTDB, by default); the
first that vouches for a track verifies it. A database that knows a track
but has no rip matching it, not even another pressing's, **contradicts**
it: a sign of a misread, reported as such (exit status 3) unless another
database verifies it.

## Correcting a finished rip: `madrip repair`

The CTDB keeps, for each entry, Reed-Solomon parity of the whole disc's
audio, which can correct a rip with errors, as CUETools does. madrip
reads the rip's files once and decodes:

- The disc's audio, from the first audio track's start to the audio's
  end, is taken as 16-bit words, and laid out in rows of 11,760 words
  (10 sectors, the stride). Each column, a word every 10 sectors through
  the disc, is a code word over GF(2^16) (polynomial
  x^16 + x^12 + x^3 + x + 1).
- The entry keeps 8 or 16 syndromes per column. The rip's syndromes XOR
  the entry's are those of an error pattern, which Berlekamp-Massey,
  Chien's search and Forney's formula find: up to 4 (or 8) wrong words in
  each column. As the columns run across the disc, that corrects any
  damaged stretch up to 4 (or 8) strides long, 40 sectors (about half a
  second) or 80 (about a second), and scattered errors anywhere.
- The rip and the entry may be other pressings, up to 5879 samples apart;
  madrip finds the rip's syndromes and CRC at any offset, without reading
  again.
- The entry's CRC of the whole window says whether the corrected audio is
  the entry's. Repair writes a new rip to another directory and reads it
  back to check that.

FLAC files are encoded again with their tags and pictures; ALAC and
WavPack files encoded again as they were, their tags copied byte for
byte; WAV, AIFF and PCM files corrected in place in the copy.

**As a rip ends** (`--repair`, `[verify] repair`, on by default), madrip
does the same by itself when the CTDB contradicts tracks of the rip and
knows the disc: once the files, cue sheet and log are written, it repairs
the rip into a directory beside them, moves each repaired track's file
(or the disc's one file) over the rip's, reads the repaired tracks'
checksums back from their files, checks them against the databases
again, and writes the cue sheet and log again. The log's header says
what came of it, and each repaired track how many samples. Only a whole
rip, every format lossless, nothing de-emphasised: a lossy file cannot
be repaired, and a de-emphasised one is not the audio the parity data is
of. It costs nothing when the CTDB does not contradict the rip, and a
read of the rip's files when it does.

## Checking files later: `madrip verify`

`madrip verify` reads a rip's files back, by its cue sheet, and checks:

- each track's CRC32 against the log's, and its AccurateRip and CTDB
  checksums against the databases, other pressings included;
- **FLAC**: the MD5 of the audio in its STREAMINFO, which libFLAC checks
  as it decodes;
- **WavPack**: every block's checksum, and the audio's MD5 when the file
  has one (madrip stores it by default, as `wavpack -m`, CUETools,
  dBpoweramp and XLD do: of the samples as a WAV file has them);
- **ALAC, WAV, AIFF and PCM** carry no checksum of their own: only the
  log's CRC32 and the databases check them;
- **data tracks**: each sector's EDC (a CRC-32 over the sector, stored in
  it) and the log's CRC32 of the file;
- the log itself: `madrip check-log` checks the checksum that ends it.

## Other processing

- **De-emphasis**: a track mastered with pre-emphasis (50/15 µs), flagged
  in the TOC or the Q sub-channel, is de-emphasised as written by default
  (`--deemphasis`), with a biquad fitted to the analogue curve at 44.1 kHz,
  within 0.007 dB of it from 20 Hz to 20 kHz. The checksums are of the
  audio as read, so the databases still check it.
- **Pregaps** come from the Q sub-channel, whose frames carry a CRC-16
  that madrip checks; a frame that fails it is not used (where the drive
  leaves the CRC zero, a frame is used if its time on the disc is the
  sector's).
- **What is before track 1** is read and, unless it is digital silence,
  kept as track 0.

Nothing else changes the samples: what the files hold is what was read,
offset-corrected.
