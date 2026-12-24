# madrip

A paranoid CD ripper for Linux, Windows and macOS: a command-line
program, `madrip`, a window, `madrip-gui`, and the C library both are
built on, `libmadrip`.

- **Exact reads.** It corrects the drive's read offset and checks every
  track against AccurateRip and the CUETools database (CTDB), other
  pressings' rips included, the CTDB's rips at every offset counted as
  CUETools counts them. A track the databases know is read plainly
  first, which is fast, and again only if they don't vouch for it or the
  drive's C2 pointers flag an error: after the whole disc, with
  libcdio-paranoia or, as EAC's Test & Copy, plainly until enough reads
  agree. A track they don't know is read with paranoia.
- **Several formats in one pass:** FLAC, Opus, MP3, ALAC, WavPack, WAV, AIFF and raw PCM, with
  ReplayGain 2.0.
- **Tags** from MusicBrainz or the disc's CD-Text, as MusicBrainz Picard
  writes them, and cover art from the Cover Art Archive.
- **The whole disc:** a cue sheet with the pregaps, hidden tracks before
  track 1, pre-emphasis, and the data tracks of Enhanced and mixed-mode
  CDs.
- **A checksummed log**, `madrip verify` to check a rip again later, and
  `madrip repair` to fix a damaged rip from the CTDB's parity data.
- **Discs noticed as they are put in**, from the system (udev, the
  kernel, DiskArbitration, Windows), never by polling: the window reads
  each, and its Bulk Rip, or `madrip watch --rip --eject`, rips a pile of
  them, one after another.

madrip is young: its first release was 0.1.0, in December 2026
([NEWS.md](NEWS.md)).
`libmadrip`'s API may change before 1.0. On Linux it has ripped real
discs, verified track by track; the Windows build has read and played a
real drive only under Wine, and on macOS it has been built and tested
but not yet used with a drive.

![madrip-gui with a disc read, its CD-Text release chosen, ready to rip into ~/Music](docs/images/window.png)

*The window, with the test suite's disc image.*

## Getting it

Each release has a source archive, a Windows zip, a macOS
disk image and a Flatpak bundle, on the
[releases page](https://github.com/nicosp/madrip/releases). Or
build it from source, or as a Flatpak, as
[docs/building.md](docs/building.md) describes. In short, with
[Meson](https://mesonbuild.com):

```sh
meson setup build
meson test -C build
meson install -C build
```

## Quick start

```sh
madrip drives                    # list the CD drives
madrip config set output.directory ~/Music   # where rips go
madrip rip                       # every audio track to FLAC
madrip rip -f flac,mp3 -o out/   # "... [CD FLAC]" and "... [CD MP3]"
madrip lookup                    # what MusicBrainz and CD-Text say
madrip verify "out/Air - Moon Safari (1998) [CD FLAC] {Astralwerks CAR 6644-2}/Air - Moon Safari.cue"
madrip-gui                       # the window
```

## Documentation

- [docs/guide.md](docs/guide.md): using madrip and the window: reading,
  verification, metadata, file names, the cue sheet and log, the
  configuration file.
- [docs/accuracy.md](docs/accuracy.md): how madrip reads, checks and
  corrects audio: the read offset, plain reads and C2 pointers, paranoia,
  secure reads, AccurateRip, the CTDB, other pressings, repair.
- [docs/building.md](docs/building.md): building, the build options, and
  the Flatpak.
- [docs/library.md](docs/library.md): libmadrip and libmadrip-app, for
  programs of your own.
- [docs/standards/](docs/standards/README.md): the standards madrip
  follows, and what it does where there is none: cue sheets, AccurateRip,
  the CTDB, disc IDs, tags.
- `man madrip`: every command and option.

## Contributing

Bug reports and changes are welcome: see [CONTRIBUTING.md](CONTRIBUTING.md).

## License

madrip is copyright the madrip authors, whom `AUTHORS` lists, and
licensed under the GNU General Public License, version 3 or later
(GPL-3.0-or-later). See `COPYING`.

The bundled libraries' licenses: LAME is LGPL-2.0-or-later, libFLAC,
libogg, libopus and libopusenc are BSD-3-Clause, libebur128 is MIT (its
bundled `sys/queue.h`, used on Windows, is BSD-3-Clause), cJSON is MIT,
libcurl is under the curl license (MIT-style), and libcdio and
libcdio-paranoia are GPL-3.0-or-later.
