# madrip's news

## 0.3.1 (not yet released)

### Verify and repair

- **PREGAP and POSTGAP anywhere in a cue sheet:** a `PREGAP` partway
  through a file was refused, and a `POSTGAP` passed over, which put the
  tracks after it in the wrong place.  Both are the disc's silence, which
  no file holds.
- **Cue sheets with tracks out of order are refused:** some of their tracks
  were left out without a word, and the rest checked as if they were the
  disc.  So is a second `PREGAP` in a track.
- **A cue sheet says which data tracks it leaves out,** and where they are
  on the disc, in a remark (`REM DATA TRACK`) that other programs pass
  over.  An Enhanced CD, its data track not kept, can now be verified
  without the log.

### The command line

- **madrip speaks Greek:** its help, its messages and the library's, where
  the system does, or with `LANGUAGE=el`.  A rip's log stays in English,
  which programs read.

### The window

- **Settings has a list of pages** in place of twelve tabs, four of them
  out of sight. Each setting has a plain name, with a line under it that
  says what it does, and its choices are in words. A format's settings are
  beside it, where it is ticked.
- **Naming shows the names as you type,** with the disc in the window, or
  what is wrong with a template and where; a button brings the default
  back.
- **Boxes to tick are seen in the dark theme,** ticked or not.
- **The servers madrip uses** are shown in their fields, which said "not
  set".
- **All of the window is in Greek,** where over half its texts were still
  English: its Save and Cancel, and what the library says in it, too.

## 0.3.0 (2026-12-23)

Verifying the rips you have, however their files have been renamed or
compressed since; a window that keeps your work and says what it does; and
fixes, a security one among them.

### Security

- **The CTDB is asked over https,** at `db.cue.tools`, and so is the parity
  data a rip is repaired from, which someone on the network could have
  changed to alter a few samples of a repair.  Nothing turns to http by
  itself.
- **An MP3 file whose ID3v2 tag says it is longer than the file** was
  padded to that length, up to 256 MB, when its tags were replaced.  It is
  refused as damaged.

### Verify and repair

- **Files compressed since are found:** a cue sheet that names `01.wav`, as
  EAC's do, is read from `01.flac` (or WavPack, ALAC, AIFF) where there is
  no `01.wav`.
- **Files renamed since** are taken by the track numbers their names begin
  with, where they are as many as the sheet names (or as those of its disc,
  `1.01`, where several share a folder), and madrip says so.
- **More cue sheets are read:** in UTF-16, and with an Enhanced CD's data
  track as EAC writes it, which is left out.  A FLAC file with an ID3v2
  tag before it is no longer taken for an MP3.
- **A FLAC file without an MD5,** cut short or damaged, was read as if it
  were whole.  Its length and its frames' checksums are checked too.
- **`madrip repair` says how far apart a pressing is with the same sign as
  `madrip verify`:** it had the other one.

### The window

- **It keeps what you typed, and the disc:** a rip done or stopped, Rip
  rips again, with the tags as they were; what was typed over a release is
  there when it is chosen again.
- **It asks before it ends a rip,** closed or by Esc, and no longer loses a
  Stop pressed right after Rip.
- **Finding your edition:** it says how many releases may be the disc, and
  **Choose…** lists them with their dates, countries, labels, catalogue
  numbers and barcodes, to find yours by what is on the case.  Bulk Rip
  asks with the same list.
- **What came of a rip** is under the track list, whole, with links to open
  its folder and to verify its files.  The title says how far a rip is, and
  that it is done, for whoever is in another window.
- **Verify and Repair have a window of their own,** with each track's
  result.
- **A disc image dropped on it** is opened; a rip's cue sheet, verified or
  opened.
- **The log is folded** behind Details, which counts the warnings in it; a
  window that had it open keeps it open.
- **The tags dialog** has the tags by their names, the MusicBrainz IDs
  last.
- **The drive list says which drive is the default,** and a drive chosen
  from it stays chosen while it is unplugged.
- **A gap before track 1** of under three seconds, which many discs have,
  is called one, and not counted as a track.
- It says what is wrong with a date or genre as it is typed, and what each
  command in the menu does.

### Also

- **A cover is asked for again,** up to three times, where the connection
  to the Cover Art Archive fails: one of its servers at times has the
  wrong certificate, which madrip refuses.
- **Tags written into an MP4 file** whose audio goes on to the end of the
  file, by its header, and which has no room for them where they were,
  could leave it unplayable.
- **The CTDB's addresses can be changed:** `--ctdb-parity-server` is new
  beside `--ctdb-server`, with `parity-server` under `[ctdb]` in the
  configuration file, and both are on Verification in the settings.

### For programs

- `ctdb_parity_server` in `madrip_rip_options` and `madrip_repair_options`,
  and `files_renamed` in `madrip_verify_report` and `madrip_repair_report`.
- **`madrip_repair_report.offset` has the other sign,** as
  `madrip_ctdb_result.shift` has it.
- The ABI is 0.2's: a program built with it runs with this.

## 0.2.0 (2026-12-22)

Security fixes, which everyone with 0.1.0 should have, and encoders of
your own.

### Security

- **On Windows, a command run after a rip** (`--after`): an album's or
  artist's name, or a folder's named after them, could run a command of
  its own where the one given used `%MADRIP_ALBUM%`, `%MADRIP_ARTIST%` or
  a path outside quotes, for `cmd` reads a variable's value as part of the
  command.  What it would take for more than text is replaced in the
  names, and the paths are put in quotes.  Batch files should have the
  paths in quotes.
- **`madrip repair`:** a cue sheet naming a file outside its own directory
  (`../../name`) had it written outside the directory given.  Refused.
- **Rip logs and cue sheets** made to name sectors no disc has: a log's
  could write past the end of the disc IDs' text, and a cue sheet's keep
  `madrip verify` reading silence without end.  Nothing is taken past 1000
  minutes.
- **Servers' answers:** two requests at once (the window's cover art and
  Settings' Find, say) could crash in libcurl; a small answer could take a
  gigabyte of memory, or half an hour that Ctrl-C did not stop; control
  characters in a title reached the terminal, and the log as lines of
  their own.  Each request has its own connection, what is taken of an
  answer has limits, and text is text alone.
- **A data track's file system** made to take hours to fix (directories
  that overlap, or a great many Rock Ridge areas) no longer does.
- **AccurateRip is asked over https,** and no redirect goes from https to
  http.  The CTDB has no https: docs/guide.md says what that means.
- **Built with hardening flags** (docs/building.md), and what madrip runs
  is not given its open files, the drive among them.

### New

- **Encoders of your own:** a `[command.NAME]` section in the
  configuration file makes any command-line encoder a format, `-f NAME`
  (fdkaac, oggenc, qaac, Monkey's Audio...): the track given as a WAV
  file on its standard input or in a temporary file, its file taken from
  its standard output or a temporary file, its arguments a template of
  the tags and its options, with no shell between (docs/guide.md,
  "Encoders of your own").  madrip tags the file itself by its
  container (FLAC, MP4, ID3v2, Ogg Opus and Vorbis, APEv2), cover and
  ReplayGain included, as it tags its own formats' files.
  The commands that read a temporary WAV file share one for a track,
  written once; `changes_input = true` gives a command that changes it
  a copy of its own.
- **Settings, Commands:** a tab to add, change and remove these
  encoders: their command, extension, input, tags (Auto by default, or
  a container) and options, each option a number in a range, a choice
  or any text, whose value the Formats tab then sets.
- **libmadrip 0.2:** `madrip_file_writer()`, for an encoder to share
  work among the formats of one writer; `madrip_writer_set_cancel()` and
  `madrip_file_cancelled()`, to give up a slow one; libmadrip-app 0.2:
  `madrip_config_remove_section()`, and `madrip_app_after_command_line()`
  for a program that runs the command after a rip itself.

### Fixed

- **Repair of one FLAC, ALAC or WavPack file for the disc** that begins
  before track 1's INDEX 01, which always failed.
- **Titles that are not UTF-8** failed a FLAC rip ("out of memory").
- **MusicBrainz busy for long** had later lookups wait, for up to a day:
  they fail at once, and it is asked again after ten minutes.  An answer
  that trickles in is given up after ten minutes.
- **FLAC tags rewritten** add the cover to a file that has none.
- **MP4 tags rewritten** keep what the encoder wrote for players: its
  gapless playback (`iTunSMPB`), which went with them, so an `.m4a`
  from another encoder played its priming and padding.
- **Tags rewritten** go through a file of a name of its own, never one
  (`NAME.tmp`) that is there already.
- **Saving the settings** through a symbolic link writes the file it is
  to, where it put a file in the link's place; and the file keeps its
  permissions.
- **Lists in the settings** may have spaces: `format = flac, mp3`.

## 0.1.0 (2026-12-21)

The first release: a command-line ripper, `madrip`, a window,
`madrip-gui`, and the library both are built on, `libmadrip`, for Linux,
Windows and macOS.

- **Reading:** libcdio-paranoia, or a plain read first for tracks the
  databases know; a track their rips do not vouch for (or whose read the
  drive's C2 pointers flag) read again after the whole disc's first
  pass, plainly, as EAC's Test & Copy, then only the sectors that differ
  read again (paranoia for those that never agree), or with paranoia
  (`--secure-read paranoia`), until as many
  reads agree as asked (`--passes`), the drive checked not to answer from
  its cache before each read again; the drive's
  read offset corrected; read speed settable; disc images read as
  drives.
- **Verifying:** AccurateRip and the CUETools database (CTDB), other
  pressings' rips included (AccurateRip's v2 ones where its pressings'
  sector 450 checksums, or the CTDB's rips, say they are, as for a CD-R
  written with another offset), the
  CTDB's confidence counting its rips at every offset within 5 sectors,
  as CUETools does, and saying at which; `madrip verify`
  checks a rip later from its files, data tracks too (each sector's EDC,
  the log's CRC32), and says if the log was changed since the rip.
- **Testing:** `madrip rip --test`, and Test in the window, read and
  check a disc as a rip would, writing nothing; in the window, Rip then
  rips it without reading the disc again.
- **Repairing:** as a rip ends, tracks the CTDB contradicts are repaired
  from its parity data by themselves (`--no-repair` not to); `madrip
  repair` fixes a damaged rip from the CTDB's
  parity data, other pressings' and other TOCs' entries included, into a
  directory of its own.
- **Writing:** FLAC, Opus, MP3 (VBR or CBR), ALAC (madrip's own
  encoder and decoder, Apple's and FFmpeg's files read too), WavPack, WAV (tags after the
  samples if asked, `wav:tags=true`), AIFF (tagged with ID3v2) and raw
  PCM, several at once; ReplayGain 2.0; tags as MusicBrainz Picard writes them, from
  MusicBrainz, CD-Text, or the Discogs and freedb releases the CTDB has
  for the TOC; cover art from the Cover Art Archive; file
  names from templates, foobar2000's title formatting, a function that
  is not one or given the wrong number of arguments refused where it is
  set.
- **Offline:** `--offline` asks nothing of the network (CD-Text and a
  drive's own offset only); `--timeout` sets how long a server is waited
  for; every request can be cancelled, connecting too
  (`madrip_ctx_set_offline()`, `madrip_ctx_set_network_timeout()`).
- **The whole disc:** a cue sheet with the pregaps and index points
  (INDEX 02 to 99, from the Q sub-channel), hidden tracks before
  track 1, pre-emphasis, Enhanced and mixed-mode CDs' data tracks (raw,
  ISO or their files; a Mac hybrid an ISO that mounts as either side;
  raw, in the cue sheet, an Enhanced CD's after `REM SESSION 02`), and a
  checksummed log.  A rip of some tracks names its log for them,
  leaving a whole rip's be.
- **The window:**
  - it reads the disc by itself when it opens and another drive is
    chosen, and says what it is doing; Refresh reads it again;
  - it reads a disc as it is put in, clears the list as it is taken
    out, and lists drives as they are plugged in, as the system tells it
    (udev or the kernel's own events, as in a Flatpak; DiskArbitration;
    Windows), by the ways the settings list, in order:
    `madrip_watch` in the library;
  - Bulk Rip, which rips each disc put in, asks which release where
    several match, and opens the tray after each;
  - choosing a release, editing the tags (the album's and titles in the
    window, every tag of the album and each track in Tags…), ticking all
    or some tracks, ripping, verifying and repairing;
  - the track list's columns as wide as dragged, kept with the window;
  - playing a track before ripping it;
  - following a rip under its track list, as EAC's extraction dialog
    shows one, but in the window: the track, what it is doing (reading,
    reading again and which round, paranoia, writing its files) and how
    fast; the whole rip's share, its time and the time left, re-reads
    counted as they are known; what the track's reads met so far (C2
    flags, sectors read differently or again, paranoia's fixes and
    skips); each track's state in the list, and its report in the log;
  - where rips go is asked the first time one needs it (starting in the
    Music folder) and kept in the settings, and the status bar says
    where;
  - Settings for every option, by tab, which apply without reading the
    disc again;
  - light and dark, its own icons (Lucide's) where the desktop has none;
    a draft Greek translation.
- **`madrip watch`:** discs and drives as they come; with `--rip`, each
  disc put in ripped, which release asked where several match, and with
  `--eject`, ejected once done, for the next.
- **No default output directory:** `madrip rip` and `madrip watch
  --rip` stop, saying how to give one, unless `-o` or
  `output.directory` does; `--test`, which writes nothing, needs none.
- **Files are never written over:** a rip whose files are there already
  is refused before the disc is read, unless `--overwrite` (or the
  setting) says to.
- **Going on with a stopped rip:** `--resume` (in the window, Keep the
  finished tracks) keeps the tracks whose lossless files AccurateRip or
  the CTDB vouches for, and rips the rest again.
- **Names:** by default a directory for each album and format,
  `Air - Moon Safari (1998) [CD FLAC] {Astralwerks CAR 6644-2}`, with
  the year the album first came out, the media, the format and the
  first label and catalog number, the parts not known left out; any
  foobar2000-style template instead (`--naming`).
- **A disc no database knows** is named by its MusicBrainz disc ID,
  `Unknown Album [DISCID]`, so two such discs never share a folder;
  `%musicbrainz_discid%` is there for any template.
- **A drive's own read offset**, `[drive.MODEL] offset` in the
  configuration file: one found from a disc (the drive not in
  AccurateRip's list) is saved there by itself, `madrip offset --save`
  saves the one it finds, `madrip drives` shows it, and the window's
  Settings, Drive has it, with Find from the disc.
- **A drive's own read size**, `[drive.MODEL] max-read`: the sectors a
  read asks for, 8 to 52 (26 by default, under 64 KiB). Less for a drive
  that fails or hangs on madrip's own, as some USB drives do on reads over
  64 KiB; more for one that takes them. Every read keeps to it: a rip,
  `madrip offset`, playing a track, and Find. A read that fails is tried
  again in smaller reads, which the rest of the rip keeps to if they
  work; on Linux a size over what the system passes the drive is
  refused.
- **Adding a disc to MusicBrainz:** for a disc whose ID MusicBrainz does
  not know, its page that adds it, in the messages, the log and
  `madrip lookup`; in the window, Add to MusicBrainz….
- **A command after each rip:** `--after COMMAND`, what the rip made in
  its environment (`MADRIP_DIR`, `MADRIP_LOG`, `MADRIP_FILES`,
  `MADRIP_EXIT`...), never in its text: to import into beets, copy to a
  server.
- **The release asked:** `madrip rip` at a terminal lists the releases
  found, where there are several, and asks which tags the disc.
- **A rip's progress at a terminal**, on one line redrawn (not with
  `-q`, nor when standard error is not a terminal): the track, what it
  is doing and how fast, the whole rip's share, time and time left, and
  what the track's reads met.
- **Packages:** for Windows a zip and an installer (MSI), for macOS an
  app on a disk image, for Linux a Flatpak; and the source with the
  libraries it needs that are not released yet.
- **Languages:** the command line, the libraries and the window speak
  the user's language where madrip has a translation (gettext's for the
  first two, the locale's or `LANGUAGE`; Qt's for the window, whose
  `[gui] language` the libraries' messages follow too), and English
  where it has none; the window has a draft Greek one.  What is written
  to files stays English in every language, numbers with a `.`: the log,
  where each error has its code (`[file-open]`) for anyone to look up,
  the cue sheet and the tags.
- **The libraries:** `libmadrip`, and `libmadrip-app` for the settings
  madrip's programs share; each header can be included alone.  A rip
  session (`madrip_rip`) copies its options, plain values all (each
  format's, provider's and drive's own settings as `NAME.KEY=VALUE`
  lines, as the configuration file's sections give them), may run more
  than once (a
  test, then the rip), is stopped by one cancel callback or
  `madrip_rip_cancel()` from any thread, says what each track came to
  (`madrip_track_result`) and whether the rip is good
  (`madrip_rip_summary.ok`), tells how it is going
  (`madrip_rip_callbacks.status`: the track, its phase and read speed,
  the rip's sectors done of all it has to read, re-reads included, and
  what the track's reads met), and fails a call made out of order with
  `MADRIP_ERR_STATE`.  Every error and message has a code, the same in
  every language and version (`madrip/codes.h`, `madrip-app/codes.h`),
  that a program tells them apart by, and a message in the process's
  language (gettext's `libmadrip` and `libmadrip-app` domains).  A
  program can add its own encoders and
  decoders to a context, replace libmadrip's or remove them
  (`madrip/codec.h`); verifying reads only lossless ones.  A reference
  made with Doxygen
  ([nicosp.github.io/madrip](https://nicosp.github.io/madrip/)).

Not yet stable: `libmadrip`'s API and ABI may change before 1.0.  On
Linux madrip has ripped real discs, verified track by track; the Windows
build has read and played a real drive under Wine, not yet on Windows
itself; on macOS it has been built and tested in CI, but not yet used
with a drive.
