# madrip's news

## 0.1.0 (not yet released)

The first release: a command-line ripper, `madrip`, a window,
`madrip-gui`, and the library both are built on, `libmadrip`, for Linux,
Windows and macOS.

- **Reading:** libcdio-paranoia, or a plain read first for tracks the
  databases know (paranoia again only if their rips do not vouch for it,
  or the drive's C2 pointers flag an error); the drive's read offset
  corrected; read speed settable; disc images read as drives.
- **Verifying:** AccurateRip and the CUETools database (CTDB), other
  pressings' rips included; `madrip verify` checks a rip later from its
  files, data tracks too (each sector's EDC, the log's CRC32).
- **Repairing:** `madrip repair` fixes a damaged rip from the CTDB's
  parity data, other pressings' and other TOCs' entries included, into a
  directory of its own.
- **Writing:** FLAC, Opus, MP3, WAV and raw PCM, several at once;
  ReplayGain 2.0; tags as MusicBrainz Picard writes them, from
  MusicBrainz or CD-Text; cover art from the Cover Art Archive; file
  names from templates.
- **The whole disc:** a cue sheet with the pregaps, hidden tracks before
  track 1, pre-emphasis, Enhanced and mixed-mode CDs' data tracks (raw,
  ISO or their files), and a checksummed log.
- **The window:** reading, choosing a release, editing the tags, ripping,
  verifying and repairing; light and dark; a draft Greek translation.

Not yet stable: `libmadrip`'s API and ABI may change before 1.0.  On
Windows and macOS madrip has been built and tested in CI, but not yet
used with a real drive.
