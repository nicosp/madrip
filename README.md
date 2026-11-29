# madrip

A paranoid CD ripper: a C library, `libmadrip`, and a command-line ripper,
`madrip`, built on it. A Qt GUI will follow.

It is early days. madrip reads the table of contents (MCN, ISRCs and
Enhanced CD layout included) and rips audio tracks exactly, with
libcdio-paranoia, to raw PCM or WAV. Next: FLAC, then Opus and MP3, drive
offsets, and AccurateRip/CTDB verification.

## Using it

```sh
madrip drives                        # list the CD drives
madrip toc                           # the default drive's table of contents
madrip rip                           # every audio track, to track01.wav...
madrip rip -t 2-4 -f pcm -o out/     # raw PCM, exactly as read
madrip rip -t 5 -f pcm -o - | aplay -f cd   # PCM to another program
madrip toc -d disc.cue               # disc images work as drives
```

`-p off|overlap|full` sets paranoia (full for drives, off for images, which
read back the same every time). If paranoia has to skip a sector it cannot
read back the same, madrip says so and exits with status 3: the rip is not
exact.

Raw PCM is 16-bit signed, little-endian, interleaved stereo at 44.1 kHz:
the bytes on the disc.

## Building

madrip needs Meson 1.3 or newer and a C11 compiler: GCC, Clang or MSVC.

```sh
meson setup build
meson test -C build
meson install -C build
```

libcdio and libcdio-paranoia come from the system if they are new enough,
and otherwise from the wraps in `subprojects/`, which build them with Meson
on Linux, macOS and Windows (MSVC and MinGW). To build everything from the
wraps into a self-contained binary:

```sh
meson setup build --wrap-mode=forcefallback -Ddefault_library=static
```

Options: `-Dcli=disabled` builds only the library, and `-Dtests=false`
skips the tests. The tests rip a generated disc image and compare every
byte, so they need Python 3 but no drive.

## The library

See `lib/include/madrip/madrip.h`. In short:

- opaque handles, no global state (except where libcdio's logging is
  process-wide), and nothing printed: errors come back as a status plus a
  message, and log messages go to a handler you set;
- blocking calls, with a progress callback that can cancel; a GUI runs them
  on a worker thread;
- the audio goes to a sink callback exactly as read, so encoders are sinks
  too.

## License

GPL-3.0-or-later. See `COPYING`.
