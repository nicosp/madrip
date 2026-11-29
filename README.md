# madrip

A paranoid CD ripper: a C library, `libmadrip`, and a command-line ripper,
`madrip`, built on it. A Qt GUI will follow.

It is early days. madrip reads the table of contents (MCN, ISRCs and
Enhanced CD layout included), rips audio tracks exactly with
libcdio-paranoia, and writes FLAC, WAV or raw PCM, several at once, with
ReplayGain 2.0 and AccurateRip and CRC32 checksums. Next: drive offsets,
AccurateRip verification and MusicBrainz metadata, then Opus and MP3.

## Using it

```sh
madrip drives                        # list the CD drives
madrip toc                           # the default drive's table of contents
madrip rip                           # every audio track to FLAC
madrip rip -f flac,wav -o out/       # out/flac/ and out/wav/, in one pass
madrip rip -T ARTIST=Someone -T ALBUM=Something
madrip rip -O flac:compression-level=5
madrip rip -t 2-4 -f pcm -o out/     # raw PCM, exactly as read
madrip rip -t 5 -f pcm -o - | aplay -f cd   # PCM to another program
madrip toc -d disc.cue               # disc images work as drives
madrip formats                       # the formats and their options
```

`-p off|overlap|full` sets paranoia (full for drives, off for images, which
read back the same every time). If paranoia has to skip a sector it cannot
read back the same, madrip says so and exits with status 3: the rip is not
exact.

Each track gets TRACKNUMBER, TRACKTOTAL, its ISRC and the disc's MCN (as
BARCODE), plus the `-T` tags. ReplayGain 2.0 is measured with libebur128
(EBU R 128, -18 LUFS reference): the track gain is tagged when the track is
done, and the album gain, gated over all the tracks together, when the
album is. The peaks tagged are true peaks; `--peak sample` tags sample
peaks, and `--no-replaygain` leaves ReplayGain out.

Raw PCM is 16-bit signed, little-endian, interleaved stereo at 44.1 kHz:
the bytes on the disc.

## Building

madrip needs Meson 1.3 or newer and a C11 compiler: GCC, Clang or MSVC.

```sh
meson setup build
meson test -C build
meson install -C build
```

It uses libcdio, libcdio-paranoia, libFLAC and libebur128. Each comes from
the system if it is new enough, and otherwise from the wraps in
`subprojects/`, which build them with Meson on Linux, macOS and Windows
(MSVC and MinGW). On Debian and Ubuntu:

```sh
sudo apt install meson libcdio-dev libcdio-paranoia-dev libflac-dev libebur128-dev
```

To build everything from the wraps into a self-contained binary:

```sh
meson setup build --wrap-mode=forcefallback -Ddefault_library=static
```

Options: `-Dcli=disabled` builds only the library, `-Dflac=disabled` leaves
FLAC out, and `-Dtests=false` skips the tests. The tests rip a generated
disc image and compare every byte, so they need Python 3 but no drive; with
the reference `flac` and `metaflac` installed, they also check the FLAC
files with those.

The tests must pass under AddressSanitizer, LeakSanitizer and
UndefinedBehaviorSanitizer, as CI runs them:

```sh
meson setup build-asan -Db_sanitize=address,undefined
meson test -C build-asan
```

## The library

See `lib/include/madrip/madrip.h`. In short:

- opaque handles, no global state (except where libcdio's logging is
  process-wide), and nothing printed: errors come back as a status plus a
  message, and log messages go to a handler you set;
- blocking calls, with a progress callback that can cancel; a GUI runs them
  on a worker thread;
- the audio goes to a sink callback exactly as read, so encoders and the
  analyses are sinks too: a `madrip_writer` encodes one track to several
  outputs at once, and a `madrip_tee` feeds it, the checksums and the
  ReplayGain measurement the same samples;
- a format is one file in `lib/src/` implementing the interface in
  `lib/src/encoder.h`.

The bundled libraries' licenses: libFLAC and libogg are BSD-3-Clause,
libebur128 is MIT (its bundled `sys/queue.h`, used on Windows, is
BSD-3-Clause), libcdio and libcdio-paranoia are GPL-3.0-or-later.

## License

GPL-3.0-or-later. See `COPYING`.
