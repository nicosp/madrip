# Using madrip

This guide covers the command line, `madrip`, and the window,
`madrip-gui`, which share their settings and configuration file. `man
madrip` lists every command and option; `madrip --help` lists them in
short. To build madrip, see [building.md](building.md).

## Commands

```sh
madrip drives                        # list the CD drives
madrip toc                           # the default drive's table of contents
madrip config set output.directory ~/Music   # where rips go, once
madrip rip                           # every audio track to FLAC
madrip rip -f flac,wav -o out/       # "... [CD FLAC]" and "... [CD WAV]"
madrip rip -T ARTIST=Someone -T ALBUM=Something
madrip rip -O flac:compression-level=5
madrip rip -f flac,mp3 -O mp3:vbr-quality=0
madrip rip -t 2-4 -f pcm -o out/     # raw PCM, exactly as read
madrip rip -t 5 -f pcm -o - | aplay -f cd   # PCM to another program
madrip toc -d disc.cue               # disc images work as drives
madrip lookup                        # what MusicBrainz and CD-Text say
madrip rip --release 2               # tag with the second release found
madrip rip -m cdtext                 # CD-Text only, no network
madrip offset                        # the drive's read offset
madrip rip --offset 48               # instead of looking it up
madrip formats                       # formats, providers and options
madrip watch                         # discs and drives, as they come
madrip watch --rip --eject           # rip each disc put in, then eject it
```

`-p off|overlap|full` sets paranoia (full for drives, off for images, which
read back the same every time). If paranoia has to skip a sector it cannot
read back the same, madrip says so and exits with status 3: the rip is not
exact.

madrip speaks the locale's language (`LC_ALL`, `LC_MESSAGES` or `LANG`,
and `LANGUAGE` before them) where it has a translation, and English
where it has none; `LANGUAGE=en madrip ...` keeps it English. What it
writes to files is English in every language: the log, which says each
error with its code (`[file-open]`) for anyone to look up, the cue sheet
and the tags. So are the lines `madrip watch` writes, which scripts read,
and option names, keywords and settings.

## Watching for discs

`madrip watch` prints each disc put in and taken out, and each drive
plugged in and unplugged, till Ctrl-C. With `--rip` it rips every disc
put in as `madrip rip` would, with the same options and settings, one at
a time (a disc already in when it starts goes first); `--eject` opens the
tray once each is done, for the next, so a pile of discs needs only
feeding. `-d` keeps it to one drive. What picks one disc's release or
tags (`--release`, `--search-artist`, `--search-title`, `--track-tag`) is
refused with `--rip`. Instead, when a disc matches several releases, or
one not by its disc ID, `madrip watch --rip` lists them and asks which
tags it, as `madrip rip` does (Enter takes the disc ID's, 0 none).
Without a terminal to ask, it takes the disc ID's. A disc
whose files are there already is not ripped (see [File names](#file-names)),
and a disc ripped at the start is not ripped again when its own news
comes late.

madrip hears of discs from the system, and never polls the drives:

- on Linux, from udev's events, once udev has read the disc; or, where
  udev is not running or cannot be seen (in a Flatpak), from the kernel's
  own events, which come a few seconds sooner. Both come from the
  kernel's polling of the drive, which udev's rules turn on (every 2 s):
  if a drive's `/sys/block/srN/events_poll_msecs` is 0, there are none,
  and madrip says so;
- on macOS, from DiskArbitration; a drive without a disc has no device
  there, so it is "plugged in" with each disc and "unplugged" with it;
- on Windows, from the `WM_DEVICECHANGE` messages it sends windows.

Where none can be had, `madrip watch` says why each could not and exits
with status 4.

## Read offset and AccurateRip

How each of the methods below works, the reading, checking and error
correction alike, is in [accuracy.md](accuracy.md).

Drives read audio a few samples early or late. `madrip rip` corrects that
by the drive's read offset, taken from the first of these:

1. `--offset`, or `[drive] offset`, for every drive;
2. the drive's own setting, `[drive.MODEL] offset`;
3. AccurateRip's list of drive offsets;
4. found from the disc itself, when AccurateRip knows it.

`madrip offset` shows each. Where the shift reaches past what the
drive can read, before the disc or past its audio, madrip puts silence, as
EAC does. Disc images need no correction.

An offset found from the disc, the drive not being in AccurateRip's list,
is saved as the drive's own, so the next disc, one AccurateRip may not
know, has it:

```ini
[drive.Optiarc_DVD_RW_AD-7740H]
offset = 48
```

The section is the drive's vendor and model, what a section's name cannot
hold made `_`; `madrip drives` shows it beside each drive, with the offset
saved. `madrip offset --save` saves the offset it finds (the disc's, if its
tracks agree, else AccurateRip's list's), and `madrip config set
drive.Optiarc_DVD_RW_AD-7740H.offset 48` sets one by hand. In the window,
**Settings**, Drive has the chosen drive's own offset, and **Find from the
disc**, which fills it in. One configuration file holds it all, so it goes
where the file goes.

MusicBrainz, the Cover Art Archive, AccurateRip and the CTDB are asked over
https, and so is the CTDB's parity data, which repairs a rip. madrip never
turns to http by itself: if one cannot be had over https, it says so.

The CTDB is at `https://db.cue.tools`, and its parity data at
`https://s3.amazonaws.com/p.cuetools.net`, the storage behind the
`http://p.cuetools.net` it gives. Should either move, or for a mirror,
`--ctdb-server URL` and `--ctdb-parity-server URL` name others, as do
`server` and `parity-server` under `[ctdb]` in the configuration file, and
Verification in the window's settings. An entry's parity file is its name
at the CTDB under that URL (`URL/26838`). An `http://` one is taken as
given, but a repair is checked by a CRC-32 alone, so someone on the network
between could then change a few samples of what it writes.

### A drive's read size

madrip asks a drive for 26 sectors (61,152 bytes) in one read, under the
64 KiB most drives and systems take. A drive that fails or hangs on reads
that size, as some USB drives and adapters do, can be given less; one
that takes more can be given more:

```ini
[drive.Optiarc_DVD_RW_AD-7740H]
max-read = 16
```

`madrip config set drive.Optiarc_DVD_RW_AD-7740H.max-read 16` sets it, and
in the window, **Settings**, Drive has it as the drive's read size. From 8
to 52 sectors; `default`, or none, is 26. Smaller reads are slower, not
less accurate. Over 27 is over 64 KiB, which many drives and systems
refuse; Linux sends a USB drive at most 120 KiB, 52 sectors, in one
command. On Linux madrip reads the drive's own limit
(`/sys/block/sr0/queue/max_hw_sectors_kb`): a read size over it is
refused, naming it, and where it is under 26 sectors madrip's reads keep
under it by themselves. Every read of the drive keeps to it, paranoia's
too, and the log says so, on its `Reads:` line. (Reads with C2 pointers,
and data tracks' raw reads, go through libcdio's READ CD, which never
asks for more than 16 sectors at once; a size under 16 makes them
smaller too.)

A read that fails is tried again, and if it fails again, in smaller
reads, down to 8 sectors. If those all read, the drive takes no reads
that size: madrip reads no more than that for the rest of the rip, says
so (`reads of 26 sectors failed, of 13 did not`), and the log's `Reads:`
line too. It is not saved: set `max-read` to keep it. A sector that
cannot be read at any size is a read error, as before.

Each track can be checked against the AccurateRip database: accurate, with
how many other rips agree (v2 and v1 checksums counted apart), not
matching, or not in the database (see `--verify` below). Enhanced CDs
are looked up under both of the IDs rippers have submitted them with.

From one disc alone, the drive's offset cannot be told from another
pressing whose audio sits elsewhere on the disc: `madrip offset` lists
every candidate, the likeliest first, and a second disc settles it.

Each track is verified by the first database of `--verify` whose rips
vouch for it (`[verify] methods`; default `accuraterip,ctdb`):

- `accuraterip`: its checksums match AccurateRip's.
- `ctdb`: its CRC matches the CUETools database's, which holds plain
  CRC32s of each track (the first track's first 10 sectors and the last
  one's last 10 to 19 left out) and knows discs AccurateRip does not.

A track neither knows rests on paranoia's read (FULL by default for
drives), reported as not verified with what paranoia found: read errors,
fixups, drift, sectors skipped, and its warnings that the drive answered
from its cache (paranoia's one seek does not evict a cache of several
segments: on an Optiarc AD-7740H about 22 sectors at each of its
1200-sector block joins were checked against the cache, and it warned
for few of them). That is no failure: exit status 3 is for a track not
exact, or one a database contradicts.

Plain first (`[drive] plain-first`, `--no-plain-first` to turn it off,
which matters only with `--secure-read paranoia`: re-read, the default,
reads every track plainly first): a
track AccurateRip or the CTDB knows is read without paranoia first, which
is fast, as dBpoweramp does; only if their rips do not vouch for it is it
read again, after the whole disc's first pass, by its secure reads (the
log gives every read's CRC32). Where the drive gives C2 error pointers, the plain read
asks for them: a sector they flag says an error occurred, and sends the
track to paranoia whatever the databases say; no flag proves nothing, so
the databases must still vouch. Cache eviction is paranoia's business,
not madrip's. Each read goes to a temporary file beside the track's,
and only the one kept is encoded. On the real drive, three tracks the
databases know took 50 s this way, where paranoia took 48 s for one of
them.

Secure reads (`--secure-read`, `[drive] secure-read`; `--passes`,
`[drive] passes`) are how a track no database vouches for is read again.
They come after the disc's first pass, as CUERipper's Test && Copy
tests the whole disc before copying it, so that the rest of the disc is read between
two reads of a track and a drive that caches audio has let go of the
first; only its CRC32 is kept from the first pass. With `paranoia` the
track is read with paranoia. With `re-read` (the default) it is read
plainly again, whole, EAC's Test & Copy, and the two reads compared
sector by sector: with `--passes 2` (re-read's default) each sector must
read alike twice, the first pass's read counted. Only the sectors that
differ, or that the drive's C2 pointers flag, are read again, until each
has; one that never does within twice `--passes` reads is read with
paranoia, whose audio is kept for it. Paranoia takes `--passes` too,
whole reads of the track: with four asked, three alike and one not, a
fifth that agrees makes four of five, and it is kept, the log listing
every read and the one that differed; reads that never agree that often
leave the last kept, not exact. Between two reads of a track at least a
minute of other audio is read, from the far end of the disc when too
little was read since, and a read of one sector just before what is read
again is timed: answered from the drive's cache, more other audio is
read first. Where that cannot be done, the log says a read may be the
cache's. [accuracy.md](accuracy.md) has the rules in full. Reads that agree say the drive read the same
twice, not that it read right: a drive that fills in what it cannot read
can do it alike twice. A track is verified only by AccurateRip or the
CTDB.

`--speed` (`[drive] speed`) sets how fast the drive reads, in times a
CD's own speed, or `max`; `auto`, the default, leaves it as it is.
`--paranoia-speed` sets it for paranoia's reads alone (tracks no database
knows, and the plain read's fallback), where reading slower can recover
sectors a fast read misses. Drives round to speeds of their own: an
Optiarc AD-7740H has two, about 9x and 18x at the disc's outside, and
reads at the slower for anything up to 16x. The log gives the speed each
track was actually read at.

A database that knows a track, none of whose rips match, may hold
another pressing's, whose audio sits a few hundred samples away: madrip
looks within 5 sectors either way, as CUETools does, from the samples at
the track's ends, without reading again (AccurateRip's by their v1
checksums: v2's cannot be shifted so). Without a match the database
contradicts the rip: the track is not verified, unless the other
database vouches for it.

Kept data tracks are checked too: every raw sector's EDC, its own
error-detecting code. A sector that never matches it, read as often as a
read error is, makes the track not exact.

`--verify none` verifies nothing, and asks neither database.

## Metadata

`madrip rip` looks the disc up with each provider in `-m` (default:
`musicbrainz,cdtext,ctdb`) and tags with the first release that matches
the MusicBrainz disc ID exactly, or the disc's CD-Text, or else one the
CTDB has for the very TOC. The `ctdb` provider gives the Discogs and
freedb releases the CUETools database has for the TOC, by how well they
fit it, from the CTDB server the rip verifies with (`--ctdb-server`);
MusicBrainz's are left to `musicbrainz` unless `-M ctdb:musicbrainz=true`.
freedb's are as people typed them, so check them. At a terminal, where
several releases are found, or one only by a close TOC, it lists them and
asks which tags the disc (Enter takes the disc ID's, 0 none); `--release
N` picks one without asking, as a script must, where releases found only
by a close TOC are used only when picked so. A provider that fails (no
network, say) is reported and skipped. The tags are those MusicBrainz Picard writes, so the
two agree.

`--offline` (`[network] offline = true`, or Network in the window's
settings) asks nothing of the network: the disc's CD-Text names it, a
drive's own offset (`[drive.MODEL] offset`) corrects it, and the rip is
read securely but verified by no database, its log saying "not asked:
offline". A server is waited for 30 seconds at most, to connect and
then while nothing comes, before the rip goes on without it:
`--timeout SECONDS` (`[network] timeout`) changes that, from 1 to 600.

For a disc its ID does not find (or not as the right release),
`--search-artist NAME` and `--search-title TITLE` search MusicBrainz too:
`madrip lookup` lists the releases found with a disc of as many tracks,
after the rest; `madrip rip` asks which, or `--release N` rips with one. In the window, **Search…**
beside the releases asks for the artist and title (the album's, to start
with) and chooses the first release found.

When MusicBrainz does not know the disc's ID, madrip gives the address of
its page that adds it, in its messages, the log and `madrip lookup`'s
output: `https://musicbrainz.org/cdtoc/attach?id=...&tracks=...&toc=...`.
There, with a MusicBrainz account, the disc ID is added to its release
(found by a search on the page), or a new release with it, so the next
lookup finds it, for everyone. In the window, **Add to MusicBrainz…**,
beside **Search…**, opens it in the browser.

Each track gets TRACKNUMBER, TRACKTOTAL, its ISRC and the disc's MCN (as
BARCODE); the release's tags replace those, except the ISRC the disc gives,
which is that pressing's own; `-T` tags replace everything.

## Data tracks

An Enhanced CD's data track (its last), or a mixed-mode disc's (its
first), is left alone unless `--data-tracks` (`[output] data-tracks`, or
the settings in the window) says how to keep it:

- `raw`: every 2352-byte sector as on the disc, headers and error
  correction included: a `.bin`, as cdrdao and Redump keep them;
- `iso`: the 2048 bytes of user data of each sector, the file system: an
  `.iso` that mounts (see below). The run-out sectors at the end of a
  Mode 2 track, which hold no user data, are left out;
- `directory`: the files in that file system, copied into a directory,
  named as Rock Ridge or Joliet has them where it does (libcdio's
  libiso9660 reads them).

Each is one file or directory beside the log, named as it with
` - Track NN`, and the log gives its mode, sectors and CRC32.

A raw data track is in the cue sheet, as a `MODE1/2352` or `MODE2/2352`
BINARY file, so that a mixed-mode disc can be burnt back whole; the audio
track after it has its pregap as a `PREGAP`. An Enhanced CD's data track
is in a session of its own, which cue sheets have no command for: it
comes after a `REM SESSION 02` line, as IsoBuster writes it; the audio,
in the first session, has none, so the line always means the gap
between sessions. A program that does not know it takes it for a comment, and the data track for one right after the
audio, without the gap between the sessions; `madrip verify` puts the
gap back, so the disc's IDs are the disc's even without the log.

A data track that is not in the cue sheet, not kept or not raw, has a
remark there, `REM DATA TRACK 56 START 266726 LENGTH 60648`, in sectors.
Other programs pass over it; `madrip verify` takes the disc's layout from
it when there is no log.

A Mac hybrid's data track has an HFS side beside the ISO 9660 one.
Where its HFS volume counts from the track, as Toast made them, an ISO of
the track keeps both sides, and mounts as either (`mount -t hfs` on
Linux, or a Mac): asked for an ISO or a directory, madrip makes that ISO,
as it cannot copy HFS's files out. A hybrid whose HFS volume is not where
its partition map says is kept raw, whole. The log says which. A track ends where the next
one's pregap starts, so a mixed-mode disc's audio pregap is not taken as
data. Both are read as raw sectors (an ISO is their user data); where
the drive or image cannot give them, the ISO comes from plain reads.

On an Enhanced CD, the file system addresses its sectors from the start
of the disc, not of the track (it is the disc's second session), so the
track's sectors as they are would not mount. madrip moves every address
(volume descriptors, path tables, directories, Rock Ridge, El Torito) to
count from the track, after checking them all, and the log says how many
it moved; raw keeps the sectors as on the disc.

## Editing the metadata

The release's tags can be changed before the rip. In the window, the
album's fields (album artist, album, date, genre) are above the tracks,
and a track's title and artist change with a double-click; choosing a
release fills them again. **Tags…** beside them (or **Edit Tags…** in the
menu, Ctrl+T, or in the track list's own menu for one track) shows every
tag of the album and of each track, as the release gives them with what
was typed over them, to change, add (a key twice for several values) or
take out; the album's go to every track, a track's over them. On the command line, `-T KEY=VALUE` tags every
track and `--track-tag N:KEY=VALUE` one track; an empty value takes the
tag out. The names, the cue sheet and the log take the tags as edited.

Tags that MusicBrainz has a vocabulary for take only its values, as
Picard writes them: GENRE one of its genres (the window offers them as
you type; several with "; " between), RELEASECOUNTRY, RELEASESTATUS,
RELEASETYPE, LANGUAGE (ISO 639-3) and SCRIPT (ISO 15924), DATE as
YYYY[-MM[-DD]], ISRC and MusicBrainz IDs. "Hip Hop" is written "hip hop",
"gb" "GB". The lists are in the source (lib/src/vocab/README.md says how
to bring them up to date), so nothing is fetched for them. CD-Text's
genres become MusicBrainz's ("Rap" is hip hop); those it has none for
(Adult Contemporary, Erotic, Soundtrack, World Music) are left out.

## Cover art

For a MusicBrainz release, madrip fetches its front cover from the Cover
Art Archive, 500 pixels wide by default (`--cover-size` 250, 1200 or
`original`), embeds it in each FLAC (a PICTURE block), Opus
(METADATA_BLOCK_PICTURE) and MP3 (APIC) file, and saves it beside the cue
sheet and log as `cover.jpg` or `cover.png` (`--cover-file NAME`; empty
saves none). `--no-cover-embed` only saves it, `--no-cover-art` leaves it
out; the log says which. A release with no cover there, or one from
CD-Text, has none; a cover that cannot be fetched does not stop the rip.

## File names

Files are named by a template, `-n`, in foobar2000's title formatting
(which Mp3tag largely shares, and MusicBrainz Picard's scripts derive
from): `%field%` for tags, `[...]` for parts that need a field to be there,
`$functions` (`$if`, `$if2`, `$num`, `$left`, `$replace`, ... see
`lib/include/madrip/template.h`), `'...'` for text as it is, and `/`
between directories. The default:

```
$if2(%album artist%,Unknown Artist) - $if2(%album%,Unknown Album '['%musicbrainz_discid%']')[ '('$left($if2(%originaldate%,%date%),4)')'] '['$if2(%media%,CD)[ %format%]']'$if($and(%label%,$not($strcmp($meta(label,0),'[no label]'))), {$meta(label,0)[ $meta(catalognumber,0)]},[ {$meta(catalognumber,0)}])/$if($greater(%totaldiscs%,1),%discnumber%-)%tracknumber%[ - %title%]
```

gives `Air - Moon Safari (1998) [CD FLAC] {Astralwerks CAR 6644-2}/07 -
Kelly Watch the Stars.flac`, or `.../2-07 - Title.flac` on the second
disc of a set: the album artist and album, the year the album first came
out (`ORIGINALDATE`, else this release's `DATE`), the media as
MusicBrainz names it (`CD` if it does not), the format, and the first
label and catalog number (MusicBrainz's `[no label]` counting as none).
What is not known is left out. A disc no database knows (or with no
network to ask) is named by its MusicBrainz disc ID,
`%musicbrainz_discid%`, which any template may use: `Unknown Artist -
Unknown Album [KG.NY06lnFMeS7Ks1mw0UPzgJX4-] [CD FLAC]/07.flac`, its cue
sheet and log
`Unknown Artist - Unknown Album [KG.NY06lnFMeS7Ks1mw0UPzgJX4-]`. So two
such discs never share a folder, and Bulk Rip and `madrip watch --rip`
can rip a pile of them. A `/` in a tag is only a character; what file systems
refuse (`\ : * ? " < > |`, Windows' reserved names, trailing dots) becomes
`_`. With several formats, each has its own directory: the default
names them by format (`... [CD FLAC]`, `... [CD MP3]`), and a template
without `%format%` (or `%codec%`) in its directories (only in the
files' names, or not at all) puts them under `out/flac/`, `out/mp3/`,
so that each keeps its own cue sheet and log.

A rip never writes over files that are there already. If any file it
would write is there (a track's, the one file's, the hidden track's, a
data track's, or the log, a rip of some tracks' named for them), it is
refused before the disc is read, and the files are left as they were.
A cover image already there is
kept, and the rip goes on. `--overwrite` (or `overwrite = true` under
`[output]`, or **Settings**, Files) writes over them, to rip a disc
again; the window asks whether to, and keeps the tags typed over.

`--resume` goes on with a rip that was stopped, by Ctrl-C, a crash or a
full disk: a track whose files are all there is kept, not read again,
when one of them is lossless (FLAC, WAV or PCM), holds the whole track,
and AccurateRip or the CTDB vouches for its audio. Every other track is
ripped again, written over; the log and cue sheet are written for the
whole rip, each kept track marked `Kept: from the rip before`. A lossy
rip, or a disc no database knows, has nothing that can be checked, so
nothing is kept. In the window, the question about files there already
offers **Keep the finished tracks**.

```sh
madrip rip -n '%artist% - %album%/%tracknumber%. %title%'
madrip rip -n '[%date% - ]%album%/%tracknumber%'
```

MusicBrainz asks for at most one request a second, and madrip keeps to it
across the whole process. Every request shares one curl connection pool,
DNS cache and TLS session cache, so lookups reuse a connection.

## Cue sheet and log

Next to the first track, named by `--album-naming` (default: `%album
artist% - %album%`), madrip writes for each format:

- a cue sheet, when the whole disc was ripped, in the layout EAC calls
  "gaps appended" and players take for a rip of one file per track: each
  pregap at the end of the previous track's file (INDEX 00 in its FILE),
  CATALOG, ISRC (the disc's own: MusicBrainz's, which may be another
  release's of the recording, only in the tags), FLAGS, PERFORMER and
  TITLE, REM GENRE, DATE and DISCID;
  UTF-8 without a byte order mark, lines ending in CR LF. The pregaps come
  from the Q sub-channel (raw P-W if the drive gives it, else formatted
  Q), or from a disc image's own cue sheet. So do index points after
  INDEX 01 (INDEX 02 to 99, which some classical and live discs have
  between movements or songs within a track): one Q frame near each
  track's end says whether it has any, and each one's start is then
  found; a frame next to one that cannot be read leaves it a sector
  early or late, which madrip says;
- a log of what madrip did and found: the drive, the read offset and where
  it came from, paranoia, the disc's IDs, the release, the TOC with its
  pregaps (track 1's with the two seconds before sector 0 that every disc
  has, as EAC's, XLD's and CUERipper's logs count them), then for each track its files, how the reading went (errors,
  fixes, skipped sectors), CRC32, AccurateRip result and ReplayGain, and a
  summary. Its last line is a SHA-256 checksum of the rest, which `madrip
  check-log` checks: it shows any change to the log, though as madrip is
  open source it cannot prove a log was not forged on purpose.

A rip of some of the tracks names its log for them, `Artist - Album
(track 56).log`, `Artist - Album (tracks 3, 7-9).log`, so that it leaves a
whole rip's log beside it be; nor does it replace a cover already there.

`madrip verify ALBUM.cue` checks a rip later, from its files: each track's
audio (FLAC, WAV or raw) against AccurateRip and the CTDB, by `--verify`'s
methods, and against the CRC32s of the rip's log, which shows a file
changed since. The disc's TOC, which the databases' IDs need, comes from
madrip's log beside the cue sheet, or `--log`'s; without one the disc is
taken to be the cue sheet's. madrip's own says where an Enhanced CD's data
track is, since 0.3.1; most others' do not, and the IDs are then wrong.
A cue sheet often names the files as they were first written: where there
is no `01.wav`, `01.flac` (or WavPack, ALAC or AIFF) is read. Files renamed
since are taken by the track numbers their names begin with, if they are
exactly as many as the sheet names, and madrip says that it did. Where
the files of several discs share a folder (`1.01`, `2-01`), they are those
of the disc in the sheet's name ("Disc 1", "CD2") or its `REM
DISCNUMBER`.
A `PREGAP` or `POSTGAP` is silence that the disc has and no file does: it is
checked with the tracks around it, wherever in a file it falls.
Tracks de-emphasised when written are not checked: their audio is not the
disc's. Data tracks kept are checked too: a raw one's every sector
against its EDC, and each file (raw or ISO) against the log's CRC32; a
data track kept as its files is not. A data track not as it was ripped
makes the exit status 3, as an audio track does.

## After each rip

`--after COMMAND` (or `after = COMMAND` under `[output]`, or **Settings**,
Files) runs a command after each rip that finishes, through the shell
(`sh -c`, or `cmd /c` on Windows), `madrip watch --rip`'s too: to import
the rip into a music library, copy it to a server, or send a
notification. What the rip made is in the command's environment, never
pasted into its text, so no tag can change what it does:

| Variable | |
|---|---|
| `MADRIP_DIR` | the directory of the log (the first format's) |
| `MADRIP_LOG`, `MADRIP_CUE` | the log and the cue sheet (empty if none) |
| `MADRIP_FILES` | every file of the rip's tracks, one a line |
| `MADRIP_EXIT` | 0, or 3: not every track exact, or one a database contradicts |
| `MADRIP_TRACKS`, `MADRIP_VERIFIED`, `MADRIP_UNVERIFIED`, `MADRIP_CONTRADICTED` | tracks ripped, and verified by a database or not |
| `MADRIP_DISCID`, `MADRIP_RELEASE` | MusicBrainz's disc ID, and the release's ID |
| `MADRIP_ARTIST`, `MADRIP_ALBUM` | the release's album artist and title |
| `MADRIP_DEVICE` | the drive or image read |

On Windows, `cmd` reads a variable's value as part of the command. So
there, what it would take for more than text is replaced in the artist
and album (`&` by `_`, `"` by `'`, `(` by `[`), and madrip puts
`%MADRIP_DIR%` and the other paths in quotes where the command does not
and they need them. In a batch file the command runs, put them in quotes
yourself: `"%MADRIP_DIR%"`.

```sh
madrip rip --after 'beet import -q "$MADRIP_DIR"'
madrip rip --after '[ "$MADRIP_EXIT" = 0 ] && rsync -a "$MADRIP_DIR" nas:music/'
```

`madrip` waits for it, and it has the terminal, so it can ask questions;
its exit status is said if it is not 0, and madrip's own stays the
rip's. The window runs it without waiting and shows its output in the
log; it has no terminal there, so a command that asks (as `beet import`
does without `-q`) gets no answer. Closing the window stops a command
still running.

## Testing a disc

`madrip rip --test` reads and checks a disc as a rip would, the read
offset, secure reads and AccurateRip's and the CTDB's checks included,
and writes nothing: no audio file, cue sheet, log or cover. Each track is
reported as a rip reports it, and the exit status is a rip's (3 if a
track is not exact, or a database contradicts it). It tells whether a
worn disc reads, or how a drive does, before ripping it. The reads'
temporary files go to `-o`'s directory and are removed; data tracks, and
what is before track 1, are not read.

In the window, Test in the menu does the same for the tracks ticked,
each track's status saying how it read; Rip then rips it.

## Repairing a rip

`madrip repair ALBUM.cue -o DIR` repairs a finished rip from the CUETools
database. For some of its entries the CTDB keeps parity data of the whole
disc's audio: enough to correct a few damaged samples in every 5880,
anywhere on the disc (a burst of up to ten sectors costs one of them),
for a rip of that entry's audio, from the same pressing or within 5879
samples of it. madrip reads the rip as `madrip verify` does, finds the
entry, and repairs it only if, corrected, its CRC is the entry's: it is
then that entry's rip exactly. The entries of the disc's own TOC come
first; then, from the CTDB's fuzzy lookup, those of other TOCs with the
same audio (another pressing's, or the disc submitted without its data
track).

The repaired rip goes into `DIR`, the cue sheet and every file as they
were: WAV and raw files with the damaged samples changed, FLAC files
encoded again with their tags and pictures, and ALAC and WavPack files
encoded again with their tags copied over as they were. It is read back to check it;
the rip itself is left as it was, and no file in `DIR` is written over.
`madrip verify` then vouches for it.

Repair needs the whole disc's audio, and cannot reach the first 10
sectors of it, its last 10 to 19, or a hidden track before track 1. A
track written de-emphasised is not the disc's audio, so a rip with one
cannot be repaired. The exit status is 0 when the rip was repaired or
needed nothing, 3 when it is too damaged (or no entry's rip), and 4 when
the CTDB has nothing to repair it from.

A rip does this by itself as it ends (`--repair`, `repair = true` under
`[verify]`, the default): when the CTDB contradicts tracks of a whole,
lossless rip that is not de-emphasised and has parity data for the disc,
the repaired files take the damaged ones' places, and the log is written
again, saying what was repaired. `--no-repair` leaves the rip as it was
read.

The parity data and its layout are CUETools': madrip decodes it with
the textbook Reed-Solomon algorithms, and checks itself against
CUETools' own test vectors.

## Pre-emphasis

Some discs, mostly of the mid-1980s, were mastered with pre-emphasis: a
treble lift that the player was to undo, which the TOC (or only the Q
sub-channel) flags. Few players undo it from a file, so by default madrip
de-emphasises flagged tracks, with a filter within 0.01 dB of the
standard's 50/15 us curve, and leaves their cue sheet's FLAGS PRE out so
that nothing undoes it twice. `--deemphasis never` keeps them as read,
bit for bit, with FLAGS PRE, for archiving or burning back to CD;
`--deemphasis force` does every track, for discs mastered so but not
flagged. The checksums, and so AccurateRip, are of the audio as read
either way; ReplayGain of the audio as written. The log says what was
done to each track.

## One file for the disc

`--single-file` (or `single-file = true` under `[output]`) writes one file
per format for the whole disc instead of one per track, in the album's
directory, where the tracks would be, named as the cue sheet and log
beside it (`--album-naming`): from what is before track 1's
INDEX 01, if anything, to the end of the audio session. Its cue sheet has
one FILE and every track's INDEX 00 and 01 where they are in it. The
tracks are still read and checked one by one: AccurateRip, the log and
the progress are per track; the file is tagged as the album, its gain the
album's. It takes no `-t`.

## Before track 1

Some discs have audio before track 1's INDEX 01, in its pregap: a hidden
track, which players reach only by rewinding from track 1. When track 1
is ripped, madrip reads it too. Audio is ripped as track 0 (`00 - Hidden
track`, by the names), and the cue sheet begins track 1 in its file, at
INDEX 00, as EAC writes it; AccurateRip has no checksums of it. Digital
silence is not kept: the cue sheet says it as track 1's PREGAP. The log
says which.

## ReplayGain

ReplayGain 2.0 is measured with libebur128 (EBU R 128, -18 LUFS
reference): the track gain is tagged when the track is
done, and the album gain, gated over all the tracks together, when the
album is. The peaks tagged are true peaks; `--peak sample` tags sample
peaks, and `--no-replaygain` leaves ReplayGain out.

Opus files carry Opus's own gains instead (RFC 7845): R128_TRACK_GAIN and
R128_ALBUM_GAIN, in 1/256 dB to reach -23 LUFS, which players of Opus
apply; no peaks.

Raw PCM is 16-bit signed, little-endian, interleaved stereo at 44.1 kHz:
the bytes on the disc.

ALAC (Apple Lossless, `-f alac`) is written by madrip's own encoder, on
every system, to `.m4a` files that iTunes, Apple Music and FFmpeg read;
they come out about the size of FLAC's. Its tags are the iTunes ones, with
Picard's names for the rest (`----:com.apple.iTunes:MusicBrainz Album Id`
and the like) and the cover. `madrip verify`, `--resume` and `madrip
repair` read ALAC files back, Apple's and FFmpeg's too. An `.m4a` file is
finished by going back to its start, so ALAC cannot be written to standard
output.

WAV files are the same bytes behind a 44-byte header, with no tags, as EAC
writes them. `-O wav:tags=true` (or `tags = true` under `[format.wav]`)
adds tags after the samples, as dBpoweramp writes them: an ID3v2.4 chunk
with every tag and the cover, and a RIFF INFO list of the few it has
(title, artist, album, track number, date, genre, comment, copyright).
foobar2000, FFmpeg and Picard read the ID3 chunk; iTunes reads neither.
The samples stay 44 bytes in, and new tags rewrite only what follows them.

WavPack (`-f wavpack`, to `.wv` files, where madrip is built with
libwavpack) is lossless, a little smaller than FLAC at its default
`level=2` (high; 0 fast, 1 normal, 3 very high, and `extra=1` to `6` for
more searching), with a checksum in every block, so a damaged file is
found as such. It also stores the audio's MD5 (`md5=true`; `md5=false`
leaves it out), as `wavpack -m`, CUETools, dBpoweramp and XLD do: of
the samples as a WAV file has them, which `madrip verify` checks and
`wvunpack -m` shows. Its tags are an APEv2 tag at the end, with Picard's names
(`Album Artist`, `Year`, `Track` as `1/12`, `MUSICBRAINZ_ALBUMID` and the
like) and the cover as `Cover Art (Front)`; foobar2000, Picard, FFmpeg and
mutagen read it. `madrip verify`, `--resume` and `madrip repair` read
WavPack files back; repair encodes one again as it was (fast, high...) and
copies its APEv2 tag over byte for byte. Hybrid WavPack, a lossy file and
a correction file, is not written: the lossy file alone is not the disc's
audio.

AIFF files (`-f aiff`) are the same samples big-endian, behind a 54-byte
header, as Macs have long played them, and always tagged: an "ID3 " chunk
after the samples, with every tag and the cover, which iTunes, Picard,
foobar2000 and FFmpeg read. `madrip verify`, `--resume` and `madrip repair`
read them back, repair changing the damaged samples in place.

## Encoders of your own

Any encoder with a command line can be one of madrip's formats: a
`[command.NAME]` section in the [configuration file](#configuration-file)
says how to run it, and `NAME` is then a format as `flac` is (`-f NAME`,
`-O NAME:OPTION=VALUE`, `[format.NAME]`, `madrip formats`, the window's
settings):

```ini
[command.fdkaac]
encode = fdkaac --silent -m %vbr% -o %output% -
extension = m4a
option.vbr = 5 (1 to 5): fdkaac's VBR mode, 5 the best

[command.vorbis]
encode = oggenc -Q -q %quality% -o - -
extension = ogg
option.quality = 6 (-1 to 10): oggenc's quality
```

madrip runs it for each track, and gives it the track as a WAV file of
CD audio, its length in the header:

- on its standard input, unless `encode` has `%input%`: then in a
  temporary file, whose path `%input%` is, for an encoder that cannot
  read a pipe. The commands that read `%input%` share one such file
  for a track, which madrip writes once and removes after them;
  madrip's temporary files are beside the track's file, named
  `.madrip-...`, or in the system's temporary directory when the files
  go to standard output (and on Windows when the folder's path has
  letters outside ASCII and no short name);
- its file is what it writes to its standard output, unless `encode` has
  `%output%`: then a temporary file it writes, whose path `%output%` is
  (ending in the extension), for an encoder that goes back to its file's
  start, as most `.m4a`'s do. LAME is one too: on its standard output
  an MP3 has no VBR header, so players show it the wrong length and
  play it without its gapless playback; give it `%output%`
  (`lame -V 2 - %output%`).

The temporary files are in a directory of madrip's own in the system's,
removed after: on Windows by its short name, which has no accents, for
an encoder that cannot open a file whose name has them. Such a program
(one that reads its arguments in the ANSI code page) gets a tag's
accents only as far as that code page has them, and `'` or `_` for a
character it would read as a quote or a backslash.

`encode` is a [template](#file-names), split into the arguments where it
has spaces: a tag's value, a path or an option's value is one argument
however many spaces it has, and nothing in it is read as anything else.
No shell runs it, so `|`, `>`, `$` and the like are only characters (a
script, `sh -c '...'`, is a program like another). `'...'` keeps spaces,
and a template's characters, in one argument: `'C:\Program Files\qaac\qaac64.exe'`.
Besides the tags (`%title%`, `%album artist%`...) it has:

| Field | |
|---|---|
| `%input%`, `%output%` | the temporary files, as above |
| `%cover%` | the front cover, in a temporary file, if the rip has one |
| `%OPTION%` | an option's value, `option.OPTION`'s |

`[...]` leaves out what is in it, all its arguments, when a field in it
is not there: `[--title %title%]` is nothing for a track without a title,
where `%title%` alone would be `?`.  For a container madrip tags (below)
the arguments need no tags.

| Key | |
|---|---|
| `encode` | the command, its program first: a name looked for in the `PATH` (and on macOS in Homebrew's directories), or its path |
| `extension` | the files' extension, without its dot; else `NAME` |
| `description` | what `madrip formats` says of it |
| `lossless` | `true` if its files keep the audio exactly; `false` by default |
| `changes_input` | `true` for a command that changes or removes the file `%input%` names: it gets a copy of its own, not the one the others share; `false` by default |
| `input` | `wav` (the default) or `raw`: the samples alone, 16-bit little-endian stereo at 44.1 kHz, for an encoder that takes no header |
| `tags` | the tags madrip writes into the file after the command: `auto` (the default, by the extension), `flac`, `mp4`, `id3v2`, `ogg` (Opus or Vorbis), `apev2`, or `none` |
| `option.OPTION` | an option `-O` and `[format.NAME]` set: its default, what it takes (`(1 to 5)`, `(fast\|slow)`, or any text if neither), then `:` and what it does |

The program has finished a track when it ends: madrip takes an exit
status other than 0 as a failure, and says the last line it printed;
nothing written is one too. `NAME` cannot be one of madrip's own
formats. On Windows a `.bat` or `.cmd` file is not run: `cmd.exe` would
read its arguments again, and a tag's text could be a command there.

madrip tags the file itself when it knows its container, as it tags its
own formats' files: the track's tags and the front cover, rewritten after
the rip with ReplayGain's and AccurateRip's.  `tags = auto` goes by the
extension:

| Extension | Tags |
|---|---|
| `flac` | FLAC's: the cover added if the command embedded none |
| `m4a`, `m4b`, `mp4` | iTunes', the encoder's gapless playback (`iTunSMPB`) kept |
| `mp3` | ID3v2 |
| `ogg`, `oga`, `opus` | Vorbis comments, Opus's ReplayGain as R128 gains |
| `ape`, `mpc`, `tak`, `ofr`, `tta`, `wv` | APEv2 |

madrip has the command write its file to a temporary file for this,
then tags it there: the file appears whole when the track is done. Any
other extension (`.aac`, say) gets only the tags the command writes,
with what `encode` gives it, and `tags = none` leaves any file so.  The
cue sheet and the log are written as for any format. In the Flatpak, only the programs in it can be run: not those
installed on the system.

## Configuration file

Each option but `-t`, `--release` and `-T` has a setting in a
configuration file, which the options given override. It is an INI file,
in UTF-8:

```ini
# ~/.config/madrip/madrip.conf
[output]
format = flac,mp3
directory = ~/Music
naming = %album artist%/%album%/%tracknumber% - %title%

[drive]
paranoia = full

[format.flac]
compression-level = 8

[tags]
COMMENT = ripped with madrip
```

`[format.NAME]` holds a format's options (`-O`), `[metadata.NAME]` a
provider's (`-M`), `[drive.MODEL]` a drive's own settings (its read
offset and read size; see [Read offset](#read-offset-and-accuraterip)), and `[tags]`
tags for every rip, which `-T` overrides.
`madrip config` lists every setting with its option, default and what it
is set to; `madrip config set output.format flac,mp3`, `get`, `add` (one
more tag value) and `unset` change it, keeping the rest of the file,
comments included, as it was. A bad value stops madrip, naming the file and
line; an unknown key is a warning.

madrip reads the first of these that is there, and only that one:

1. `madrip.conf` next to the madrip executable, for an install that keeps
   everything in one directory;
2. yours: `$XDG_CONFIG_HOME/madrip/madrip.conf`, else
   `~/.config/madrip/madrip.conf` (`~/Library/Application Support/madrip/`
   on macOS, `%APPDATA%\madrip\` on Windows);
3. the system's: `madrip/madrip.conf` in each of `$XDG_CONFIG_DIRS`
   (if it is not set, `/etc/xdg`, or `/Library/Application Support` on
   macOS), then in the build's configuration directory (`/etc`,
   `/usr/local/etc`); `%PROGRAMDATA%\madrip\` on Windows.

`madrip config path` says which. `madrip config set` changes that file,
but for the system's: then it writes yours, starting as a copy of it.
`--config FILE` reads another, `--no-config` none. Each `--no-` option has
its opposite (`--replaygain`, `--no-quiet`) to undo the
file's setting.

## The window

`madrip-gui` is madrip in a window (Qt 6 Widgets), over the same library,
settings and configuration file as the command line. Where no output
directory is set, the window asks for one (starting in the Music folder)
the first time a rip needs it, and keeps it in the settings; the status
bar says where rips go, a link to open it. Choose a drive (the first in
the list is the system's default, whichever that is; one chosen by its
name stays chosen, unplugged or not), or
open a disc image: its table of contents is read and looked up, and the
release found by disc ID is chosen (another, or none, can be; what you
typed over one is there again when you choose it again). Where several
may be the disc, the window says how many, and **Choose…** lists them
side by side: type the barcode or catalogue number on the case, spaces
or not, to find yours. **Refresh**
reads the disc and looks it up again, as if it had just been put in.
Tick the tracks and **Rip**: each track's row shows how its reading
goes, then what AccurateRip says of it; **Stop** stops, as Esc does,
which asks first, as closing the window does. What came of the rip is
under the track list, with links to open its folder and to verify its
files, and in the window's title if you are in another window.
**Details** shows the log, and says how many warnings are in it while it
is folded. A disc image dropped on the window is opened; a cue sheet of
audio files, a rip's, can be verified or opened. **Rip** can then rip again, with the
tags as you left them. Before ripping,
a track's ▶ plays it, as read from the disc, until it ends or its ■ is
pressed; reading the disc, ripping or ejecting stops it. **Settings**
edits the configuration file, page by page, a field for each setting and
each format's and provider's options, keeping the rest of the file as it
was. What each does is said under it, in the window's words; its tool tip
has the longer description and the command line's option for it. **Formats**
has the formats to write, and beside them the settings of the one chosen;
**Naming** shows, as a template is typed, the name it gives the first
track of the disc in the window (or of an album made up), or what is wrong
with it; **Advanced** has the servers, the network and how discs are noticed. Like
the command line, the window takes `--config FILE` and `--no-config`.

**Verify…** checks a finished rip from its cue sheet's files, as `madrip
verify` does, and **Repair…** repairs one from the CTDB's parity data
into a directory of its own, as `madrip repair` does. Each has a window
of its own, with every track's result and the verdict; the disc in the
main one has no part in it. **Stop** stops either. A
track's row shows how far it is, its reads and then the writing of its
files.

**Eject** opens the drive's tray (`madrip eject` on the command line).
The window notices discs as `madrip watch` does: a disc put in the drive
chosen (any, with the default drive) is read, if the window is not busy,
or once it is done; one taken out clears the list; drives plugged in and
unplugged come and go from the list. **Settings**, Advanced, **Notice
discs with** lists this system's ways in the order tried (on Linux udev, then
the kernel's events); none ticked, it does not, and **Refresh** reads a
disc put in.

**Bulk Rip…**, in the menu (☰), rips a pile of discs: each one read from
then on is ripped, every audio track, and its tray opened after (unless
that is unticked), for the next. Where several releases match a disc, or
one not by its disc ID, the window asks which tags it, or skips the disc.
A disc whose files are there already, or that cannot be read, is not
ripped, and its tray opened all the same; the status bar counts the
discs ripped and not. **Stop** stops the disc being ripped,
and Bulk Rip with it; **End Bulk Rip**, in the menu, ends it after the
disc being ripped.
The window comes back as it was left: its size and place, the split
between the tracks and the log, the columns, and the drive or disc image
chosen last, kept in `window.ini` beside the configuration file
(nothing is kept with `--no-config`). Shortcuts: F5 refresh, Ctrl+O open
an image, Ctrl+R read, Ctrl+Return rip, Esc stop, Ctrl+E eject, Ctrl+,
settings (the platform's own where it has one), F1 about, Ctrl+Q quit;
each button's tool tip says its own.

The release chosen shows its front cover, small, beside it, as the Cover
Art Archive has it (when `[cover] enabled`); the rip fetches its own, at
the size set.

The window speaks the system's language where it has a translation, and
Qt's own dialogs with it; `[gui] language = en` keeps it English, or names
another (`el`). Greek is the first, a draft still to be checked. The
messages from the library under it, a rip's and its errors, follow the
window's language, not the system's, where madrip has them translated;
the settings' longer descriptions, in their tool tips, are English. Adding a language is in
[Building madrip](building.md#translations).

**About** shows madrip's version and the libraries it uses, each with the
version it reports when it runs and its license; **Copy versions** puts
them on the clipboard for a bug report, as `madrip --version` prints them.

Its colours follow the system's light or dark scheme, as it changes;
`[gui] theme = light` or `dark` (Settings, Window) keeps one. Where the
platform does not follow a scheme asked for (many Linux desktops, Qt
before 6.8), the window takes Qt's Fusion style with madrip's palette.

On Linux it installs a desktop entry and its icon under the ID
`io.github.nicosp.madrip`; on Windows both programs carry the icon. The
icon is drawn in `data/icons/madrip.svg` (and `madrip-small.svg`, bolder,
for 16 and 24 px); `data/icons/make-icons.sh` makes the PNGs and the .ico
from them, which are kept in the repository.
