# Building madrip

madrip builds on Linux, Windows (MSVC or MinGW) and macOS. It needs
Meson 1.3 or newer and a C11 compiler: GCC, Clang or MSVC.
The window needs a C++17 compiler and Qt 6 (Core, Gui, Widgets; Test for
its test), and is built when they are there (`-Dgui=enabled` to insist,
`disabled` to leave it out). With Qt 6 Multimedia too, it plays tracks
before ripping them (`-Dplayback`, likewise).

```sh
meson setup build
meson test -C build
meson install -C build
```

It uses libcdio (2.3 or newer, the first to follow a cue sheet's FILE
line), libcdio-paranoia, libebur128 and cJSON, and if they are there libFLAC,
libwavpack, libopusenc (and libopus), LAME and libcurl, and on Linux libudev, to notice
discs put in from udev's events (`-Dudev`; without it, from the kernel's
alone). Each
comes from the system if it is new enough, and otherwise from the wraps in
`subprojects/`, which build them with Meson on Linux, macOS and Windows
(MSVC and MinGW). With libcdio from its wrap, libcdio-paranoia comes from
its wrap too, built against it.

The libcdio and libcdio-paranoia wraps pin commits with a Meson build,
which neither project has released yet (so a build is the same whenever
it is made): `main` in [libcdio-C](https://github.com/libcdio/libcdio-C)
(Meson since [#138](https://github.com/libcdio/libcdio-C/pull/138)), and
`master` in
[libcdio-paranoia](https://github.com/libcdio/libcdio-paranoia) (Meson
since [#82](https://github.com/libcdio/libcdio-paranoia/pull/82)). Both
mark their exported symbols, so that MSVC can build them as DLLs.

On Debian and Ubuntu:

```sh
sudo apt install meson ninja-build libflac-dev libmp3lame-dev libopusenc-dev \
  libwavpack-dev libebur128-dev libcjson-dev libcurl4-openssl-dev libudev-dev
# The translations of the libraries and the command line:
sudo apt install gettext
# The window, and its translations:
sudo apt install qt6-base-dev qt6-base-dev-tools qt6-l10n-tools qt6-multimedia-dev
```

libcdio and libcdio-paranoia come from the wraps there: the
distributions' are older than the 2.3 madrip needs.

madrip needs libcurl 7.84 or newer, whose set-up is safe from any thread;
an older system libcurl is passed over for the wrap. On macOS, madrip uses
the system's own libcurl, which has Apple's TLS and the system's
certificates, if it is new enough. curl's wrap is curl 8.24.0, with the Meson
build proposed for WrapDB (for 8.23.0) brought up to 8.24.0, kept in
`subprojects/packagefiles/curl` until WrapDB has it; on Windows it uses the
system's TLS (Schannel).

madrip, and the libraries built from the wraps, are built with what the
compiler has against memory errors: the stack protector, the C library's
checked functions (`_FORTIFY_SOURCE`), read-only relocations and
position-independent programs, and Control Flow Guard with MSVC. A
distribution's own `_FORTIFY_SOURCE` in `CFLAGS` is left as it is;
`-Dhardening=false` leaves all of it to the builder.

To build the libraries from the wraps into a self-contained binary (curl
still from the system on Linux, as its wrap would need OpenSSL; on Windows
`--wrap-mode=forcefallback` takes it from its wrap too):

```sh
meson setup build -Ddefault_library=static \
  --force-fallback-for=libcdio,libcdio_cdda,libcdio_paranoia,flac,wavpack,lame,libebur128,libcjson
```

Options: `-Dcli=disabled` builds only the library; `-Dflac`, `-Dwavpack`,
`-Dopus`, `-Dmp3` and `-Dnetwork` (`auto` by default) take libFLAC,
libwavpack, libopusenc, LAME and libcurl, and so FLAC, WavPack, Opus, MP3
and MusicBrainz, or leave them out (WavPack's wrap is madrip's own
Meson build of its release, in `subprojects/packagefiles/wavpack`): a format or provider left out is
still listed by `madrip formats`, as not built, and asking for it says what
it needs. `-Dtests=false` skips the tests; `-Dtest-hooks=true` lets them
also check reads that go wrong, which a build to ship leaves out. The tests rip a generated disc image and
compare every byte, and look it up on a fake MusicBrainz on localhost, so
they need Python 3 but no drive or network; with the reference `flac` and
`metaflac`, `wvunpack`, FFmpeg or (on macOS) `afconvert` installed, they
also check the files with those.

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

## Translations

madrip is translated in four places, each with its own catalogues:

| What | Catalogues | Made with |
|---|---|---|
| libmadrip's messages | `po/libmadrip/LANG.po` | gettext |
| libmadrip-app's messages | `po/libmadrip-app/LANG.po` | gettext |
| the command line's | `po/madrip/LANG.po` | gettext |
| the window's | `gui/translations/madrip_LANG.ts` | Qt Linguist |

gettext's need its libintl (glibc's own on Linux) and its tools
(`gettext` on Debian, Homebrew and MSYS2); the window's need Qt 6's
Linguist tools. A build without libintl is in English, and one with
msgfmt still makes the catalogues; `-Dtranslations=enabled` insists on
both, and `disabled` leaves them out. Homebrew's libintl is not where
the compiler looks: give the build its prefix,
`-Dc_args=-I$(brew --prefix gettext)/include` and
`-Dc_link_args=-L$(brew --prefix gettext)/lib` (`cpp_` too, for the
window). For MSVC, vcpkg's `gettext-libintl:x64-windows-static-md`,
linked statically, with its `include` in `c_args` and its `lib` in
`/LIBPATH:` link arguments (libiconv's libraries are found there too),
and msgfmt from anywhere, MSYS2's say, named in a native file
(`[binaries] msgfmt = '...'`), as CI does.

A package carries the catalogues beside its programs, where
`madrip_translations_dir()` finds them: `share\locale` in the Windows
zip (`data/windows/package.ps1`), `Contents/Resources/locale` in the
macOS app (`data/macos/make-app.sh`).

A language for one of gettext's, DOMAIN being `libmadrip`,
`libmadrip-app` or `madrip`:

```sh
meson compile -C build DOMAIN-pot      # po/DOMAIN/DOMAIN.pot, from the sources
msginit -i po/DOMAIN/DOMAIN.pot -l el_GR.UTF-8 -o po/DOMAIN/el.po
echo el >> po/DOMAIN/LINGUAS
# translate po/DOMAIN/el.po, with Poedit, Lokalize or an editor; then
msgfmt --check --check-format -o /dev/null po/DOMAIN/el.po
```

`meson compile -C build DOMAIN-update-po` brings every LANG.po up to the
sources after they change. The build makes each into
`LANG/LC_MESSAGES/DOMAIN.mo`, which `meson install` puts under
`share/locale`, where the libraries look for them by themselves (on
Windows, `..\share\locale` beside the DLL or program). To try one,
`LANGUAGE=el madrip toc`. A message is a whole sentence with its
plural forms, never one put together from pieces, and a translator sees
where each is said (its `#:` lines).

The window's is `gui/translations/madrip_LANG.ts`, listed in that
directory's `madrip_translations.qrc` and in `gui/meson.build`'s
`translation_languages`; `meson compile -C build madrip-lupdate` brings
the .ts files up to date with the sources, and Qt Linguist edits them.
They are built into the window itself. The window sets the libraries'
language to its own (`[gui] language`).

## The libraries' reference

With Doxygen, `meson compile -C build api-docs` makes the reference of
libmadrip and libmadrip-app from their headers, with
[library.md](library.md) as its first page, in `build/docs/api/html`.
`-Ddocs=enabled` builds and installs it with the rest;
`-Ddocs-werror=true` makes a Doxygen warning, such as a public name not
documented, an error.

## Packages

The packages a release has, each made by a script that CI runs too, so
that one made by hand is the same:

| Package | Made by | Or |
|---|---|---|
| Source, with the subprojects | `meson dist -C build --include-subprojects` | |
| Windows zip | `data/windows/package.ps1` | `meson compile -C build package` |
| Windows installer (MSI) | the same, with `-Msi` | `meson compile -C build package-msi` |
| macOS app and disk image | `data/macos/make-app.sh` | `meson compile -C build package` |
| Flatpak bundle | `flatpak/make-bundle.sh` | `meson compile -C build package` |

The `package` targets build what they need first and put the packages in
`build/packages`.

## Windows zip and installer

`data/windows/package.ps1 -Build BUILD -Out OUT [-Msi]` makes
`madrip-VERSION-windows-x64.zip` from an MSVC build: both programs, Qt's
DLLs and plugins (`windeployqt`), the MSVC runtime beside them, the
documentation and `licences\`. It checks that every DLL the programs and
Qt need is in it or is Windows' own, and that the command line starts.
With `-Msi`, it also makes `madrip-VERSION-windows-x64.msi` of the same
files with [WiX](https://wixtoolset.org) 5 (`data/windows/madrip.wxs`):
installed for every user in `Program Files\madrip`, the window in the
Start menu, `madrip.exe` on the PATH; a later version replaces an earlier
one, and it uninstalls from Settings. Neither is signed, so SmartScreen
warns before the first start.

From a Visual Studio x64 developer prompt, with Qt's `bin` on the PATH:

```powershell
dotnet tool install --global wix --version 5.0.2
meson setup build --wrap-mode=forcefallback -Ddefault_library=static -Dbuildtype=release -Dgui=enabled
meson compile -C build package-msi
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

It ends by mounting the disk image and starting both programs from it.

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

`flatpak/make-bundle.sh OUT VERSION` builds it the same way into a single
file, `madrip-VERSION-ARCH.flatpak`, that `flatpak install --user` takes.

It may use the CD drive (`--device=all`), the network (MusicBrainz,
AccurateRip, the CTDB, the Cover Art Archive), the sound (PulseAudio or
PipeWire's, to play a track) and `~/Music`, where rips go by default; another output directory needs `flatpak override --user
--filesystem=PATH io.github.nicosp.madrip`.
