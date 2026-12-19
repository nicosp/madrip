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
- a context's formats are libmadrip's own until the program changes
  them (`madrip/codec.h`, below): it can add its own encoders and
  decoders, replace libmadrip's of the same name, or remove them. The
  metadata providers are built in. In madrip's sources, a built-in
  format is one file in `lib/src/` implementing `lib/src/encoder.h`, and
  a provider one implementing `lib/src/provider.h`.

## A first program

A whole rip in one session: the disc in a drive (or a disc image, a cue
sheet) to FLAC, named as madrip names its files, checked against
AccurateRip and the CTDB, with a cue sheet and a log. Every call that
can fail says why in a `madrip_error`.

<!-- tests/meson.build builds and runs this program: keep it whole. -->
```c
#include <stdio.h>
#include <string.h>

#include <madrip/madrip.h>

static void on_message(void *data, const madrip_rip_message *m)
{
    (void)data;
    printf("%s%s\n", m->level >= MADRIP_LOG_WARNING ? "warning: " : "",
           m->text);
}

static void on_track(void *data, const madrip_rip_track *track)
{
    (void)data;
    printf("track %d: %s\n", track->number, track->paths[0]);
}

int main(int argc, char **argv)
{
    /* myripper [DRIVE-OR-CUE [DIRECTORY [--offline]]] */
    madrip_error err;
    madrip_ctx *ctx = madrip_ctx_new(&err);
    if (!ctx) {
        fprintf(stderr, "%s\n", err.message);
        return 1;
    }
    /* The application, in the cue sheet and log; MusicBrainz wants a
     * way to reach whoever runs it. */
    madrip_ctx_set_application(ctx, "myripper", "1.0", NULL);
    madrip_ctx_set_user_agent(
        ctx, "myripper/1.0 ( https://example.org/myripper )", NULL);
    if (argc > 3 && strcmp(argv[3], "--offline") == 0)
        madrip_ctx_set_offline(ctx, true);

    madrip_rip_options options;
    madrip_rip_options_init(&options);
    options.device = argc > 1 ? argv[1] : NULL; /* NULL: the default drive */
    options.directory = argc > 2 ? argv[2] : ".";
    options.formats = "flac";

    madrip_rip_callbacks callbacks;
    madrip_rip_callbacks_init(&callbacks);
    callbacks.message = on_message;
    callbacks.track_done = on_track;

    madrip_status st = MADRIP_OK;
    madrip_rip *rip = madrip_rip_new(ctx, &options, &callbacks, &err);
    if (!rip)
        st = err.status;
    if (st == MADRIP_OK) /* the drive, the TOC, the read offset */
        st = madrip_rip_open(rip, &err);
    if (st == MADRIP_OK) /* the release, from MusicBrainz and CD-Text */
        st = madrip_rip_lookup(rip, &err);
    if (st == MADRIP_OK) /* every track */
        st = madrip_rip_run(rip, NULL, 0, &err);
    if (st == MADRIP_OK) {
        const madrip_rip_summary *s = madrip_rip_summary_get(rip);
        printf("%d of %d tracks verified; %s\n", s->verified, s->tracks,
               s->ok ? "a good rip" : "see the log");
    } else {
        fprintf(stderr, "%s\n", err.message);
    }
    madrip_rip_free(rip);
    madrip_ctx_free(ctx);
    return st == MADRIP_OK ? 0 : 1;
}
```

Built as below, `./myripper /dev/cdrom ~/Music` rips the disc there.
The session's other calls choose another release
(`madrip_rip_choose()`), rip some tracks only, or test a disc without
writing anything; the lower-level calls (`madrip_read_track()`, a
`madrip_writer`, `madrip_cue_sheet_new()`) do it all by hand.

## A program's own formats

A context starts with libmadrip's encoders (`madrip_encoder_get()`) and
decoders (`madrip_decoder_get()`); a NULL context, in those calls and in
`madrip_output_new()`, means libmadrip's own. A program changes a
context's, before using the context, with:

- `madrip_ctx_add_encoder()`, a `madrip_encoder_class`: its info (a
  name, the extension, whether it is lossless, its options), its
  settings' size and an `init`, an option setter, a stream's size, and
  `open`, `write`, `finish` and `close`; `update_tags` if a file's tags
  can be written again. It writes with the `madrip_file` it is opened
  with (`madrip_file_write()`, and `madrip_file_seek()`,
  `madrip_file_tell()` and `madrip_file_read()` unless the file is
  standard output: `madrip_file_can_seek()`), never a `FILE *`, which a
  library with another C runtime could not use. A rip, a writer and
  `madrip_output_new()` take it as one of libmadrip's;
- `madrip_ctx_add_decoder()`, a `madrip_decoder_class`: its info, and
  `recognise`, from a file's first `MADRIP_DECODER_HEAD` bytes, then
  `probe` (its length) and `read` (its samples, to a sink); `read_tags`
  if it can. `madrip_verify_files()`, `madrip_repair_files()` and a rip
  that resumes read a file with the first decoder, in order, that
  recognises it. A decoder is *lossless* or not
  (`madrip_decoder_info.lossless`): only a lossless one is read, and
  every built-in one is. A lossy one is there to recognise its files, so
  that verifying them fails with `MADRIP_E_FILE_NOT_LOSSLESS`, saying
  why, for no lossy file's audio is the disc's. A lossless decoder that
  gives more or fewer frames than its `probe` said fails the file as
  damaged;
- a class named as one of the context's replaces it, in its place: an
  encoder "flac" of the program's own is the one a rip's `flac` format
  uses, and a decoder "wav" reads the context's WAV files;
- `madrip_ctx_remove_encoder()` and `madrip_ctx_remove_decoder()` take
  one away, by name: an encoder removed is a format the context does not
  know, and a decoder removed leaves its files unread.

The classes and what they point to are the program's, and must outlive
the context and every output made from it. Errors an encoder or decoder
returns are set with `madrip_error_set()`, with a code (`madrip/codes.h`)
where one says what went wrong, or `MADRIP_CODE_NONE`; their messages
are shown as they are, not translated.

`madrip_repair_files()` writes a file of a program's format again with
the context's encoder of its decoder's name, and the tags its decoder
reads; without one it fails, `MADRIP_E_REPAIR_ENCODER`. libmadrip's own
formats it writes again its own way, even with their encoders replaced
or removed. libmadrip-app checks its settings' formats against the
context it is given, so that `output.format` and `[format.NAME]` take a
program's own formats and refuse those it removed.

## Errors, codes and languages

A `madrip_error` says which error it is twice over: for a program, its
`status` (`MADRIP_ERR_*`, what kind of failure) and its `code`, and for a
person, its `message`.

- **Codes** (`madrip/codes.h`) are one for each message: `MADRIP_E_*` for
  libmadrip's errors, and `MADRIP_M_*` for the messages a rip tells
  (`madrip_rip_message.code`), which are not errors. libmadrip-app's own
  errors have codes from 1001 on (`madrip-app/codes.h`,
  `MADRIP_APP_E_*`); the errors it shares with libmadrip, such as a file
  that cannot be opened, have libmadrip's. A code is the same in every
  language and version: a program tells errors apart by it, never by
  the message. `madrip_code_name()` (or `madrip_app_code_name()`, which
  knows both) gives its name, `file-open` for `MADRIP_E_FILE_OPEN`, for
  a log or a bug report. Each code's English is in its header.
- **Messages** are in the process's language, by gettext: the locale's
  `LC_MESSAGES`, or `LANGUAGE` before it, where libmadrip has a
  translation, and English where it has none. The libraries never call
  `setlocale()`: a program that wants its users' language calls
  `setlocale(LC_ALL, "")` once at its start, as madrip does (Qt does it
  for a Qt program). libmadrip's messages are gettext's `libmadrip`
  domain and libmadrip-app's its `libmadrip-app` domain, as UTF-8; each library
  finds its translations by itself, in the install's locale directory, or
  on Windows in `..\share\locale` beside its DLL (or the program it is
  linked into). A build without
  libintl (`-Dtranslations=disabled`, or one that finds none) says
  everything in English. `madrip_translations_dir()` says where the
  catalogues are, for a program's own domain to be bound there too.
- **What is written to files is English**, whatever the language: the
  rip log, which people compare and paste into forums, says each error
  in English with its code, `x.flac: cannot open [file-open]`; the cue
  sheet, the tags and the files' names are the same in every language.
  Numbers in them are written with a `.` and letters' case changed by
  ASCII, whatever the locale's `LC_NUMERIC` and `LC_CTYPE` say.
- `madrip_status_string()` says a status in the process's language too.
  An encoder's or decoder's own errors (`madrip_error_set()`) are a
  program's, and libmadrip says them as they are given.
- libmadrip-app's configuration warnings (`madrip_config_warning_cb`)
  are errors too, with their codes: `MADRIP_APP_E_SETTING_UNKNOWN` for
  a key no madrip knows, say.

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
programs that keep their settings their own way. It is madrip's own,
not a library for other rippers: the file it finds is madrip's, its
schema is madrip's options and a program cannot add its own; another
program fills `madrip_rip_options` itself:

- the configuration file (`config.h`): where it is looked for, reading
  and saving it as it was but for what changed, and a schema of every
  setting with its type, default, option and description, for a settings
  dialog to be built from;
- the settings a rip takes (`settings.h`): overrides (the options given,
  or a window's unsaved changes) over the file over the defaults, each
  value checked, and each format's and provider's options and the tags
  applied from them; and a rip session's options from them
  (`madrip_settings_rip_options()`).
