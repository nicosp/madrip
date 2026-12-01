# Building madrip

madrip builds on Linux, Windows (MSVC or MinGW) and macOS. It needs
Meson 1.3 or newer and a C11 compiler: GCC, Clang or MSVC.
The window needs a C++17 compiler and Qt 6 (Core, Gui, Widgets; Test for
its test), and is built when they are there (`-Dgui=enabled` to insist,
`disabled` to leave it out).

```sh
meson setup build
meson test -C build
meson install -C build
```

It uses libcdio (2.3 or newer, the first to follow a cue sheet's FILE
line), libcdio-paranoia, libebur128 and cJSON, and if they are there libFLAC,
libopusenc (and libopus), LAME and libcurl. Each comes
from the system if it is new enough, and otherwise from the wraps in
`subprojects/`, which build them with Meson on Linux, macOS and Windows
(MSVC and MinGW). With libcdio from its wrap, libcdio-paranoia comes from
its wrap too, built against it.

The libcdio and libcdio-paranoia wraps pin commits of branches in the
libcdio project's own repositories that add a Meson build, which neither
has released yet (so a build is the same whenever it is made):
`export-macros` in
[libcdio-C](https://github.com/libcdio/libcdio-C) (its Meson build is
proposed in [#138](https://github.com/libcdio/libcdio-C/pull/138)) and
`meson-export-symbols` in
[libcdio-paranoia](https://github.com/libcdio/libcdio-paranoia). Both also
mark their exported symbols, so that MSVC can build them as DLLs.

On Debian and Ubuntu:

```sh
sudo apt install meson ninja-build libflac-dev libmp3lame-dev libopusenc-dev \
  libebur128-dev libcjson-dev libcurl4-openssl-dev
# The window, and its translations:
sudo apt install qt6-base-dev qt6-base-dev-tools qt6-l10n-tools
```

libcdio and libcdio-paranoia come from the wraps there: the
distributions' are older than the 2.3 madrip needs.

On macOS, madrip uses the system's own libcurl, which has Apple's TLS
and the system's certificates. curl's wrap is curl 8.23.0, with the Meson
build proposed for WrapDB, kept in `subprojects/packagefiles/curl` until
WrapDB has it; on Windows it uses the system's TLS (Schannel).

To build the libraries from the wraps into a self-contained binary (curl
still from the system on Linux, as its wrap would need OpenSSL; on Windows
`--wrap-mode=forcefallback` takes it from its wrap too):

```sh
meson setup build -Ddefault_library=static \
  --force-fallback-for=libcdio,libcdio_cdda,libcdio_paranoia,flac,lame,libebur128,libcjson
```

Options: `-Dcli=disabled` builds only the library; `-Dflac`, `-Dopus`,
`-Dmp3` and `-Dnetwork` (`auto` by default) take libFLAC, libopusenc, LAME
and libcurl, and so FLAC, Opus, MP3 and MusicBrainz, or leave them out: a format or provider left out is
still listed by `madrip formats`, as not built, and asking for it says what
it needs. `-Dtests=false` skips the tests. The tests rip a generated disc image and
compare every byte, and look it up on a fake MusicBrainz on localhost, so
they need Python 3 but no drive or network; with the reference `flac` and
`metaflac` installed, they also check the FLAC files with those.

madrip's own code builds with every warning that points at unportable or
undefined C (`-Wpedantic` with C11, `-Wconversion`, `-Wcast-align=strict`,
`-Wvla` and more; `/W4` with MSVC), and must build without any:
`-Dstrict=true` makes them errors, for madrip's code only (`-Dwerror` would
reach the libraries in `subprojects/` too). The libraries' headers are
included as system headers, so their warnings stay theirs.

The tests must pass under AddressSanitizer, LeakSanitizer and
UndefinedBehaviorSanitizer, as CI runs them:

```sh
meson setup build-asan -Db_sanitize=address,undefined -Dstrict=true
meson test -C build-asan
```

## macOS app

`data/macos/make-app.sh BUILD OUT` makes `madrip.app` from a build with the
window (`-Dgui=enabled`), with the command line beside it in
`Contents/MacOS`, and a disk image of it. Qt's frameworks, and the other
libraries they need, are copied into it by Qt's `macdeployqt` (Homebrew's
`qt` has it), with their licences and those of madrip's libraries in
`Contents/Resources/licences` (`data/licences.sh`), and it is signed ad
hoc: Gatekeeper asks before opening it
the first time, as it is not notarised. It runs on the macOS and the
processor it was built on and later (CI's: Apple silicon).

```sh
brew install meson ninja qt
meson setup build --wrap-mode=forcefallback -Ddefault_library=static -Dgui=enabled
meson compile -C build
data/macos/make-app.sh build dist
```

## Flatpak

`flatpak/io.github.nicosp.madrip.yml` builds the window and the command line
on the KDE runtime (Qt 6, libcurl, FLAC, Opus and LAME come with it;
libcdio and libcdio-paranoia are the branches the wraps follow, pinned):

```sh
flatpak install --user flathub org.kde.Sdk//6.10 org.kde.Platform//6.10
flatpak-builder --user --install --force-clean build-dir \
    flatpak/io.github.nicosp.madrip.yml
flatpak run io.github.nicosp.madrip                    # the window
flatpak run --command=madrip io.github.nicosp.madrip rip   # the command line
```

It may use the CD drive (`--device=all`), the network (MusicBrainz,
AccurateRip, the CTDB, the Cover Art Archive) and `~/Music`, where rips go
by default; another output directory needs `flatpak override --user
--filesystem=PATH io.github.nicosp.madrip`.
