# The library

`#include <madrip/madrip.h>` has the whole library; each module's
header can be included alone, as `<madrip/rip.h>` or `<madrip/encode.h>`,
and `<madrip/core.h>` has what the rest share: the context, errors,
drives, the TOC and reading. See `lib/include/madrip/madrip.h`. In short:

- everything starts from a context, `madrip_ctx`, which holds all the
  library keeps between calls: the log handler, the HTTP connection pool,
  the User-Agent, caches. The library has no global state of its own;
  what remains is forced by its libraries (libcdio's process-wide log
  handler, which madrip replaces once and routes to the calling context;
  libcurl's counted global set-up). Contexts are independent;
- opaque handles, and nothing printed: a call that makes an object returns
  it, or NULL, and the others a status; why one failed comes in a
  `madrip_error`, a status plus a message, and log messages go to the
  context's handler; memory a call gives the caller (a string, a
  picture's bytes) is freed with `madrip_free()`, or libmadrip-app's with
  `madrip_app_free()`, not `free()`, as each library may have its own C
  runtime;
- blocking calls, with a progress callback and a cancel callback, asked
  between reads; a GUI runs them on a worker thread;
- the options, callbacks and TOC a caller allocates start with their
  size, set by their `_init` macro (`madrip_toc_init()` for the TOC), so
  that a later library with more fields still reads a program built
  against an older one; the results the library makes start with theirs;
  the rest of the structs are fixed;
- a rip from start to end is one session (`madrip/rip.h`): the formats
  and names, the disc, the metadata lookup (the caller may choose another
  release), AccurateRip and the read offset, every track to every format,
  ReplayGain, the cue sheet and the log, with callbacks for progress,
  messages, cancelling and each track done. It takes plain options;
  libmadrip-app fills them from the settings. It never writes over a
  file: before anything is read, `madrip_rip_run()` works out every file
  the rip would write and fails with `MADRIP_ERR_EXISTS` if one is
  there, naming it. That leaves the session to run again after
  `madrip_rip_set_options()` with `overwrite`, as the window does when
  asked to replace the files;
- a watch (`madrip/watch.h`) reports discs put in and taken out, and
  drives plugged in and unplugged, from the system's own notifications
  (udev's events or the kernel's on Linux, DiskArbitration on macOS,
  `WM_DEVICECHANGE` on Windows), by the first of the caller's methods
  that can be had, on a thread of its own. It never polls: where none can
  be had it fails, saying why, and a caller that wants discs noticed
  anyway polls itself;
- the audio goes to a sink callback exactly as read, so encoders and the
  analyses are sinks too: a `madrip_writer` encodes one track to several
  outputs at once, and a rip feeds it, the checksums and the ReplayGain
  measurement the same samples;
- a program that rips with the lower-level calls instead of a session
  (`madrip_read_track()` into a `madrip_writer`) writes the cue sheet a
  session would with `madrip_cue_sheet_new()` (`madrip/report.h`), and
  names itself in it, and in a session's cue sheet and log, with
  `madrip_ctx_set_application()`;
- MP3 files carry an ID3v2.4 tag with the frames Picard writes, and LAME's
  Info frame, so they play gapless;
- a format is one file in `lib/src/` implementing the interface in
  `lib/src/encoder.h`, and a metadata provider one implementing
  `lib/src/provider.h`.

## Building a program against it

`meson install` puts the headers under `include/madrip/` (and
`include/madrip-app/`), the shared libraries in the library directory and
a pkg-config file for each, `madrip.pc` and `madrip-app.pc`:

```sh
cc -o myripper myripper.c $(pkg-config --cflags --libs madrip)
```

A Meson project takes `dependency('madrip')` (or `'madrip-app'`), which
is also how it builds madrip as a subproject. A static build's
pkg-config file and Meson dependency define `MADRIP_STATIC` for the
caller (see `madrip/export.h`). The installed libraries and programs
carry no run path: they are found in the library directory, as any
system library is. Use the installed files, not those in a build
directory, whose run paths point into the build tree.

## libmadrip-app

What madrip's own programs share, the command line and the window, is a second library over libmadrip, `libmadrip-app`
(`app/include/madrip-app/`), so that libmadrip stays free of it for
programs that keep their settings their own way:

- the configuration file (`config.h`): where it is looked for, reading
  and saving it as it was but for what changed, and a schema of every
  setting with its type, default, option and description, for a settings
  dialog to be built from;
- the settings a rip takes (`settings.h`): overrides (the options given,
  or a window's unsaved changes) over the file over the defaults, each
  value checked, and each format's and provider's options and the tags
  applied from them; and a rip session's options from them
  (`madrip_settings_rip_options()`).
