# Cue sheets

No standard defines cue sheets. The nearest to one is the manual of the
program they come from: the CDRWIN User's Guide, Golden Hawk Technology,
Appendix A, "Cuesheet Commands"
([PDF, archived](https://web.archive.org/web/2007id_/http://www.goldenhawk.com/download/cdrwin.pdf)).
Other programs have added to it and changed it since.
[libodraw's notes](https://github.com/libyal/libodraw/blob/main/documentation/CUE%20sheet%20format.asciidoc)
describe some of that. (The "CUE SHEET" of SCSI's MMC is another thing: a
binary table sent to a recorder.)

madrip has cue sheets in three places, and they are not the same:

| Where | Code |
|---|---|
| [Written](#written) after a rip | `lib/src/report.c` |
| [Read](#read-by-verify-and-repair) by `madrip verify` and `madrip repair` | `cue_parse()` and what follows it, `lib/src/ripfiles.c` |
| Opened as a disc, for `toc` and `rip` | libcdio, by its own rules: its manual has them |

Times are `mm:ss:ff`, 75 frames (sectors) a second, from the start of the
`FILE`.

## Written

The text is UTF-8 without a byte order mark, its lines ending in CR LF.
Names are in double quotes. A cue sheet has no way to write a `"` in one,
so it becomes `'`.

First the disc, each line only if it is known, but `REM DISCID`, which is
always there:

| Line | What |
|---|---|
| `REM GENRE "..."` | The `GENRE` tag |
| `REM DATE yyyy` | The year of the `DATE` tag |
| `REM DISCID xxxxxxxx` | The [freedb ID](databases.md#disc-ids), in capitals |
| `REM COMMENT "..."` | The program and its version |
| `CATALOG nnnnnnnnnnnnn` | The disc's MCN, or else the `BARCODE` tag, if it is 13 digits, or 12 (a 0 is put before them) |
| `PERFORMER`, `TITLE` | The album's artist and title |
| `REM DATA TRACK nn START s LENGTH n` | Each data track the sheet has no `FILE` for: [madrip's own](#data-tracks-left-out) |

Then each track:

| Line | What |
|---|---|
| `TRACK nn AUDIO` | Or `MODE1/2352` or `MODE2/2352`, for a data track kept raw |
| `TITLE`, `PERFORMER` | From its tags |
| `ISRC` | The disc's own only: MusicBrainz's may be another release's of the recording |
| `FLAGS` | `DCP`, `4CH` and `PRE`, in that order; no `PRE` if the file was de-emphasised, or a player would do it again |
| `INDEX 00` | The pregap |
| `INDEX 01`, `INDEX 02` to `99` | As on the disc |

`FILE`'s type follows the extension: `MP3` for `.mp3`, `AIFF` for `.aiff`
and `.aif`, `BINARY` for `.pcm`, `.bin` and `.raw`, and `WAVE` for all
others. CDRWIN has no types for FLAC and the other formats since, and
players take `WAVE` for them.

**A file for each track** is laid out as EAC's "gaps appended":

- A track's pregap is at the end of the file before it. Its `TRACK` and
  `INDEX 00` come in that `FILE`, and its own `FILE` begins at `INDEX 01`.
  CDRWIN's rules do not allow a track in two files; EAC, and the programs
  that read its sheets, do.
- Audio before track 1, if it was kept (track 0), is the first `FILE`, and
  track 1's `INDEX 00` is at its start. If it was not kept, it is a
  `PREGAP`.
- A pregap after a data track is a `PREGAP`: that track's file ends where
  the pregap begins.
- A data track in a later session comes after `REM SESSION nn`, as
  IsoBuster writes it. The files leave out the gap between the sessions
  (11,400 sectors). The first session has no `REM SESSION`.
- Data tracks that were not kept raw have no `TRACK`, only the remark
  [below](#data-tracks-left-out).

```
FILE "01 - One.flac" WAVE
  TRACK 01 AUDIO
    INDEX 01 00:00:00
  TRACK 02 AUDIO
    INDEX 00 03:10:20
FILE "02 - Two.flac" WAVE
    INDEX 01 00:00:00
REM SESSION 02
FILE "03.bin" BINARY
  TRACK 03 MODE2/2352
    INDEX 01 00:00:00
```

**One file for the disc** has one `FILE`, with every index where it is in
it, and only the audio session's tracks.

`POSTGAP`, `CDTEXTFILE`, `SONGWRITER` and `SCMS` are never written.

### Data tracks left out

```
REM DATA TRACK 56 START 266726 LENGTH 60648
```

This is madrip's own; no other program is known to write or read it. Both
numbers are in decimal, in sectors: where the track starts on the disc (its
LSN, an Enhanced CD's after the gap between the sessions, even from a disc
image, which leaves that out), and how long it is. With it the sheet has the
whole disc's layout, and so its IDs, without the log.

EAC writes a last `TRACK nn MODEx/2xxx` instead, with an `INDEX 00` where
the audio ends. madrip does not: libcue (Audacious, GNOME's file indexer)
and libcdio's releases so far refuse a sheet that has one, and it does not
say how long the track is. A remark is passed over by all.

## Read, by verify and repair

These need to know which samples were at which place on the disc, and
read no more than that. Titles and codes are passed over.

**The text** is UTF-8, with or without a byte order mark, or UTF-16 with
one. In any other encoding, only file names outside ASCII are a problem;
see below for what is done when a file is not found. Lines end in LF or CR
LF. Commands must be in capitals.

| Command | What madrip does |
|---|---|
| `FILE name type` | The name in quotes, or one word, relative to the sheet unless absolute. The type must be there. What the file is, is told from its content; the type counts only if that is not known: `BINARY` is raw little-endian samples, `MOTOROLA` big-endian ones, and any other type is refused. Lossy files are refused |
| `TRACK nn type` | 1 to 99, from any number, then one after another. `AUDIO`, or data of 2352 or 2048 bytes a sector (`MODE1/2352`, `MODE1/2048`, `MODE2/2352`...). `MODE2/2336`, `CDI/2336` and `CDG` are refused |
| `TRACK nn MODEx/2xxx` | EAC's, for an Enhanced CD's data track, which it does not read: left out, with its indexes |
| `INDEX 00`, `INDEX 01` | The pregap, and the track's start. Every track must have an `INDEX 01` |
| `INDEX 02` and up | The time must be a valid one, and is not used |
| `PREGAP`, `POSTGAP` | Silence that the disc has and no file does, checked with the tracks around it |
| `REM SESSION nn` | The tracks after it are in that session: the gap of 11,400 sectors that the files leave out is put back. Refused if it goes back, or puts the first track in a session after the first |
| `REM DATA TRACK nn START s LENGTH n` | A data track that no file holds, before or after the sheet's own tracks. If these do not fit the files and one another, all of them are passed over |
| `REM DISCNUMBER n` | Which disc of a set, to find its files where several discs' are together |
| All others | Passed over, unknown ones too: `REM`, `CATALOG`, `CDTEXTFILE`, `FLAGS`, `ISRC`, `TITLE`, `PERFORMER`, `SONGWRITER`... |

**Where a file is.** Files follow one another on the disc in the sheet's
order, each taking up whole sectors, with the silence of `PREGAP` and
`POSTGAP` put in between or, where one file has the samples of both sides,
within it.

**A file that is not there** is looked for by the same name with another
extension (`flac`, `wv`, `m4a`, `wav`, `aiff`, `aif`), and then by track
number; [the guide](../guide.md#cue-sheet-and-log) says how.

**The disc's layout** is taken from madrip's log, if it is there, and must
agree with the sheet. Without it, the sheet is all of the disc there is.

### Rules, and sheets that break them

| CDRWIN's rule | madrip |
|---|---|
| `PREGAP` comes before the track's indexes | Refused after an `INDEX 00` or `01` in the same `FILE` |
| One `PREGAP` a track | Refused if there are two |
| `POSTGAP` comes after the track's indexes, one a track | Refused before `INDEX 01`, and if there are two; an `INDEX 00` or `01` after it is refused too |
| Indexes go up one by one, from 0 or 1 | Not checked |
| The first `INDEX` in a file is at 00:00:00 | Not checked. What is before it is part of the disc |
| Tracks go up one by one | Refused if not |
| `FILE` comes before any `TRACK` | Refused if not |
| `CATALOG`, `ISRC` and `FLAGS` have their forms and places | Not checked |

(The manual says it of a track's first index; it can only be meant of a
file's.)

Tracks must also be in the disc's order: an `INDEX 00` or `01` before the
last one in the same `FILE` is refused, and so is a sheet with a track that
begins past its file's end.

`tests/test_internal.c`, `tests/test_metadata.py` and the sheets in
`tests/fuzz/corpus/cue/` test the reader.
