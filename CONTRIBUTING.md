# Contributing to madrip

Bug reports, fixes and new features are all welcome. This file says how
to report a problem, where things are, and what a change needs before it
goes in.

## Reporting a bug

A security problem is reported privately: see [SECURITY.md](SECURITY.md).
Otherwise, the issue form asks for what helps. Please include:

- **The versions:** `madrip --version`, or **About**, then **Copy
  versions**, in the window. Both list the libraries madrip runs with.
- **The system:** the operating system, and how madrip was installed
  (built from source, the Flatpak).
- **The drive**, as `madrip drives` names it, for anything about reading.
- **What you ran and what happened:** the command or the steps in the
  window, and madrip's output.
- **The rip's log**, whole, if there is one. It ends with a checksum, so
  please attach it as it is rather than an edited copy.
- **The disc**, for a problem with one disc: `madrip toc` shows its table
  of contents, and `madrip lookup` what MusicBrainz and CD-Text say.

## Where things are

| Directory | What it holds |
|---|---|
| `lib/` | libmadrip, the ripping library. Its public headers are in `lib/include/madrip/`, its code in `lib/src/`. |
| `app/` | libmadrip-app: the configuration file and the settings, shared by the command line and the window. |
| `cli/` | The command line, `madrip`, and its man page, `madrip.1`. |
| `gui/` | The window, `madrip-gui`: Qt 6 Widgets, and its translations. |
| `data/` | The desktop entry, the AppStream metadata and the icons. |
| `tests/` | The tests, and the disc image and fake servers they use. |
| `subprojects/` | Meson wraps for the libraries madrip uses. |
| `flatpak/` | The Flatpak manifest. |
| `docs/` | The user guide, building, and the library's design; the standards and formats madrip follows, in `docs/standards/`. |

[docs/library.md](docs/library.md) explains how the library is put
together: contexts, rip sessions, sinks, encoders and providers.

## Building for development

[docs/building.md](docs/building.md) has the dependencies. For
development, build with warnings as errors, and keep a second build with
the sanitizers:

```sh
meson setup build -Dstrict=true
meson test -C build

meson setup build-asan -Db_sanitize=address,undefined -Dstrict=true
meson test -C build-asan
```

`-Dstrict=true` turns warnings in madrip's own code into errors, but not
in the libraries under `subprojects/`.

## Tests

`meson test` runs everything: the library's tests in C, the command
line's and the metadata tests in Python 3, and the window's with Qt Test,
on Qt's offscreen platform. A change in what madrip does comes with a
test that shows it.

The tests follow a few rules, and new tests must too:

- **No drive.** They rip a disc image that `tests/make_image.py`
  generates, and compare every byte.
- **No network.** MusicBrainz, AccurateRip, the CTDB and the Cover Art
  Archive are fakes on localhost (`tests/with_servers.py`,
  `tests/test_metadata.py`). On Linux, this checks that nothing reaches
  out:

  ```sh
  unshare -rn sh -c "ip link set lo up && meson test -C build"
  ```

- **No configuration of yours.** `tests/meson.build` points the
  configuration directories at one that doesn't exist, so neither your
  file nor the system's is read. A test that needs one writes its own.
- **Clean under the sanitizers.** AddressSanitizer, LeakSanitizer and
  UndefinedBehaviorSanitizer all pass. A leak fails the tests.
- **Fuzzed.** The parsers of what madrip reads from outside have fuzz
  targets, which also run over their corpus as tests:
  [tests/fuzz/README.md](tests/fuzz/README.md). A change to one of them
  is worth a few minutes of fuzzing.

## Code

- **Portable C11** for the library and the command line, and C++17 for
  the window. madrip builds on Linux, Windows (MSVC and MinGW) and macOS,
  with GCC, Clang and MSVC, and without a warning on any of them.
- **Layout:** as `.editorconfig` and `.clang-format` say: four spaces, no
  tabs, and C within 80 columns. `git clang-format` formats the lines you
  changed, and CI checks them on pull requests. The whole tree was
  formatted once, in one commit that `.git-blame-ignore-revs` lists:
  `git config blame.ignoreRevsFile .git-blame-ignore-revs` makes
  `git blame` look past it.
- **Every source file** starts with its license:

  ```c
  /*
   * This file is part of madrip.
   * SPDX-License-Identifier: GPL-3.0-or-later
   *
   * What this file does.
   */
  ```

- **The library** keeps no global state of its own and prints nothing.
  Errors come back as a `madrip_status` with a message in a
  `madrip_error`, and log messages go to the context's handler. Every
  public declaration in `lib/include/madrip/` has a comment that says
  what it does.
- **Names** in the libraries' API:
  - functions `madrip_<subsystem>_<verb>`: `madrip_rip_run`,
    `madrip_drive_open`, `madrip_tags_set`; a subsystem is a module's
    (`madrip_ctdb_`, `madrip_offset_`, `madrip_vocab_`) or an object's
    (`madrip_writer_`, `madrip_release_`), and lives in one header;
  - types `madrip_<thing>`, opaque where they can be: `madrip_rip`,
    `madrip_drive`; macros and enum values `MADRIP_<THING>`;
  - a list's length and an index into it are `size_t`
    (`madrip_rip_options.verify_count`, `madrip_verify_track_at()`'s);
    a tally (`madrip_rip_summary.exact`, tracks verified) is an `int`;
  - `_new` and `_free` make and free an object (`_free` takes NULL);
    `_init` fills an options struct with the defaults, to change after
    (a macro: see the structs below);
  - a function that makes an object (a handle with a `_free`, `_close`
    or the like) returns it, or NULL if it fails, with why in an
    optional `madrip_error *err`, its last parameter:
    `madrip_drive *madrip_drive_open(ctx, device, err)`. NULL always
    means it failed: one that finds nothing returns an empty object.
    Every other function that can fail returns a `madrip_status`, `err`
    its last parameter too;
  - a collection is counted with `_count` and read with `_at(index)`,
    NULL or false past the last: `madrip_tags_count`, `madrip_tags_at`;
  - `get_` is for a lookup by key (`madrip_tags_get(tags, key)`), one of
    a built-in list by index, NULL past the last
    (`madrip_encoder_get(index)`), a getter with a `set_` to match
    (`madrip_drive_get_max_read`), or one whose plain name is a type's
    (`madrip_drive_get_info`, as `madrip_drive_info` is a type). Any other
    property has none: `madrip_drive_device`, `madrip_rip_toc`;
  - libmadrip-app's are `madrip_config_`, `madrip_settings_` or, for the
    rest, `madrip_app_`;
  - `madrip_version()` alone stands outside a subsystem.
- **Structs** in the libraries' API, once released:
  - those a caller allocates and the library reads, which may gain
    fields, have their size: `madrip_read_options`,
    `madrip_rip_options`, `madrip_verify_options`,
    `madrip_repair_options`, `madrip_fetch_options`,
    `madrip_data_options`, `madrip_watch_options`,
    `madrip_settings_options` and `madrip_rip_callbacks`: what a caller
    gives. What the library gives back is its own (below), never a
    struct of the caller's it fills. `size_t size` is their first field,
    the size
    the caller was built with, which their `_init` macro passes to a
    `_sized` function. The
    library touches only that many bytes: a field the caller's struct
    does not have whole (`MADRIP_HAS_FIELD`, in `lib/src/internal.h`)
    takes its default, and a size smaller than the first version's, 0.1,
    whose fields all are, is `MADRIP_ERR_INVALID_ARGUMENT` (each `.c`'s
    `_FIRST` mark: the end of 0.1's last field). A caller starts one with its `_init`,
    never `= {...}` or `memset`;
  - a new field of one of them goes at the end, never between, and has
    a default for callers built without it: its `_init_sized` sets it
    with `MADRIP_SET_DEFAULT`, and where the struct is taken it is
    copied only `if (MADRIP_HAS_FIELD(caller, field))`. Nothing is
    removed or moved;
  - a result the library makes, which may gain fields, is the library's
    to allocate, never the caller's: `madrip_data_result`,
    `madrip_iso_relocation`, `madrip_iso_extraction`,
    `madrip_accuraterip_result`, `madrip_ctdb_result`, `madrip_component`,
    `madrip_disc_ids`, `madrip_read_stats`, `madrip_rip_summary`,
    `madrip_verify_report` and `madrip_repair_report`, and their tracks;
    and what describes the library's encoders, providers and ways to
    watch drives (`madrip_encoder_info`, `madrip_provider_info`,
    `madrip_watch_method_info`). A
    function returns it, or hands it out in a `**result` (NULL: not
    wanted, and NULL if it fails), for `madrip_free()` or its own `_free`;
    or it is part of something that is freed (a report's tracks, the
    session's),
    or the library's own for as long as it is loaded
    (`madrip_component_get()`'s, `madrip_encoder_get()`'s). Its first
    field is `size_t size`, the
    library's `sizeof`: a caller built with a newer header checks a
    field added since with `MADRIP_HAS_FIELD()`, in `madrip/core.h`;
  - a struct the library owns and hands out by pointer
    (`madrip_rip_track`, libmadrip-app's `madrip_config_key`) may gain
    fields at its end too: a caller never
    has a newer one than the library's. It points to a struct that can
    grow (`madrip_rip_track.stats`, `madrip_verify_track.ar`), never
    holds one, which would move the fields after it; nor an array of
    them: a list of what can grow is behind a `_count` and an `_at()`
    (`madrip_rip_track_at()`, `madrip_verify_track_at()`);
  - the TOC, `madrip_toc`, is the caller's (a 43 KB value, often on the
    stack, that the caller may make by hand), and has a size its
    `madrip_toc_init()` sets: `madrip_read_toc()` writes no further than
    it, and a function given a TOC reads a field newer than the first
    version's only if `MADRIP_HAS_FIELD()` says it is there (a TOC made
    by hand, its size 0, is the first version's). New fields go after
    `tracks[]`; `madrip_track`, in an array there, cannot grow, so what
    is new of a track is an array of its own after it. A struct that
    holds a TOC holds a pointer to it (`madrip_verify_report.toc`);
  - the rest are frozen: what they hold is fixed by what they describe
    (`madrip_track`, `madrip_drive_info`, `madrip_error`,
    `madrip_picture` (an image file: how it is embedded is
    `madrip_output_set_picture()`'s), `madrip_checksums` (a checksum
    more is a function of `madrip_checksum`'s) and the like). Something
    new for them is a new struct, or a new function;
- **Headers include what they use, never an umbrella.** `madrip/madrip.h`
  and `madrip-app/madrip-app.h` gather the libraries for programs; no
  other header includes them, but `madrip/core.h` (the context, errors,
  drives, the TOC, reading) and the modules whose names it uses. Every
  public header must compile alone: `tests/meson.build` builds each, the
  first thing included, as C and as C++.
- **Versions** of the API, after 0.1, the first release:
  - what a version adds is marked `MADRIP_AVAILABLE_IN_x_y` (libmadrip-app's
    `MADRIP_APP_AVAILABLE_IN_x_y`) in place of `MADRIP_API`, and
    documented `@since x.y`. What 0.1 has is marked `MADRIP_API` and has
    no `@since`;
  - what it deprecates keeps working, marked
    `MADRIP_DEPRECATED_IN_x_y_FOR(its_replacement)` (or
    `MADRIP_DEPRECATED_IN_x_y`, with none) and documented `@deprecated`:
    a program that supports an older libmadrip
    (`MADRIP_VERSION_MIN_REQUIRED`) is not warned;
  - a new minor version, before anything is marked with it, has its
    macros: `MADRIP_VERSION_x_y` in `lib/include/madrip/version.h.in`, its
    block in each `export.h` (as 0.1's), its macros in `PREDEFINED` in
    `docs/Doxyfile.in`, and its checks in `tests/meson.build`;
  - the ABI is kept: a program built with a release runs with any later
    one of the same major version. CI's `abi` job
    (`.github/abi-check.sh`) builds the last release, by its `v` tag, and
    fails a change that would break such a program. Until there is a
    release, it passes. A break, where one cannot be helped, is a new
    major version, which gives the libraries a new soname: theirs is the
    major version (Meson's default, from `version:` in `lib/meson.build`
    and `app/meson.build`), so 0.2 keeps 0.1's ABI as 1.1 would 1.0's.

### Common changes

- **A format:** one file in `lib/src/` implementing `lib/src/encoder.h`.
- **A metadata provider:** one file implementing `lib/src/provider.h`.
- **A setting:** an entry in the schema in `app/src/config.c`, where it
  reaches the rip's options in `app/src/settings.c`, the option in
  `cli/main.c`, the man page, and [docs/guide.md](docs/guide.md). The
  window builds its settings dialog from the schema.
- **A translation:** [docs/guide.md](docs/guide.md#the-window) says how
  to add a language and bring the `.ts` files up to date.

## Commits and pull requests

- **One change a commit**, with the tests passing at each.
- **The message:** a subject that says what changed, and a body that says
  why, and how it was tested. A change that needed a real drive says
  which.
- **The documentation:** update the man page, `docs/` and the
  `--help` text with the change.
- **CI** builds and tests every pull request on Linux (GCC, Clang, the
  sanitizers, and a static build from the wraps), macOS, Windows (MSVC,
  and MinGW's UCRT64 and MINGW64), and as a Flatpak. All of them must
  pass.

## License

madrip is GPL-3.0-or-later, and contributions are taken under the same
license. Add your name to `AUTHORS` with your first contribution: its
authors hold madrip's copyright together.
