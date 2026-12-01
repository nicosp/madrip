# madrip

A paranoid CD ripper: a C library, `libmadrip`, and a command-line ripper,
`madrip`, built on it. A Qt GUI will follow.

It is early days. madrip reads the table of contents (MCN, ISRCs and
Enhanced CD layout included), rips audio tracks exactly with
libcdio-paranoia, and writes FLAC, Opus, MP3, WAV or raw PCM, several at once, with
ReplayGain 2.0, tagged from MusicBrainz or the disc's CD-Text, corrects the
drive's read offset, checks every track against AccurateRip, and writes a
cue sheet with the disc's pregaps and a checksummed log. Next:
Opus, and more metadata sources.

## Using it

```sh
madrip drives                        # list the CD drives
madrip toc                           # the default drive's table of contents
madrip rip                           # every audio track to FLAC
madrip rip -f flac,wav -o out/       # out/flac/ and out/wav/, in one pass
madrip rip -T ARTIST=Someone -T ALBUM=Something
madrip rip -O flac:compression-level=5
madrip rip -f flac,mp3 -O mp3:vbr-quality=0
madrip rip -t 2-4 -f pcm -o out/     # raw PCM, exactly as read
madrip rip -t 5 -f pcm -o - | aplay -f cd   # PCM to another program
madrip toc -d disc.cue               # disc images work as drives
madrip lookup                        # what MusicBrainz and CD-Text say
madrip rip --release 2               # tag with the second release found
madrip rip -m cdtext                 # CD-Text only, no network
madrip offset                        # the drive's read offset
madrip rip --offset 48               # instead of looking it up
madrip formats                       # formats, providers and options
```

`-p off|overlap|full` sets paranoia (full for drives, off for images, which
read back the same every time). If paranoia has to skip a sector it cannot
read back the same, madrip says so and exits with status 3: the rip is not
exact.

### Read offset and AccurateRip

Drives read audio a few samples early or late. `madrip rip` corrects that
by the drive's read offset: from `--offset`, or else AccurateRip's list of
drive offsets, or else found from the disc itself when AccurateRip knows
it (`madrip offset` shows both). Where the shift reaches past what the
drive can read, before the disc or past its audio, madrip puts silence, as
EAC does. Disc images need no correction.

Each track can be checked against the AccurateRip database: accurate, with
how many other rips agree (v2 and v1 checksums counted apart), not
matching, or not in the database (see `--verify` below). Enhanced CDs
are looked up under both of the IDs rippers have submitted them with.

From one disc alone, the drive's offset cannot be told from another
pressing whose audio sits elsewhere on the disc: `madrip offset` lists
every candidate, the likeliest first, and a second disc settles it.

Each track is verified by the first database of `--verify` whose rips
vouch for it (`[verify] methods`; default `accuraterip,ctdb`):

- `accuraterip`: its checksums match AccurateRip's.
- `ctdb`: its CRC matches the CUETools database's, which holds plain
  CRC32s of each track (the first track's first 10 sectors and the last
  one's last 10 to 19 left out) and knows discs AccurateRip does not.

A track neither knows rests on paranoia's read (FULL by default for
drives), reported as not verified with what paranoia found: read errors,
fixups, drift, sectors skipped, and its warnings that the drive answered
from its cache (paranoia's one seek does not evict a cache of several
segments: on an Optiarc AD-7740H about 22 sectors at each of its
1200-sector block joins were checked against the cache, and it warned
for few of them). That is no failure: exit status 3 is for a track not
exact, or one a database contradicts.

Plain first (`[drive] plain-first`, `--no-plain-first` to turn it off): a
track AccurateRip or the CTDB knows is read without paranoia first, which
is fast, as dBpoweramp does; only if their rips do not vouch for it is it
read again with paranoia, whose read is kept (the log gives the plain
read's CRC32 too). Where the drive gives C2 error pointers, the plain read
asks for them: a sector they flag says an error occurred, and sends the
track to paranoia whatever the databases say; no flag proves nothing, so
the databases must still vouch. Cache eviction is paranoia's business,
not madrip's. Each read goes to a temporary file beside the track's,
and only the one kept is encoded. On the real drive, three tracks the
databases know took 50 s this way, where paranoia took 48 s for one of
them.

`--speed` (`[drive] speed`) sets how fast the drive reads, in times a
CD's own speed, or `max`; `auto`, the default, leaves it as it is.
`--paranoia-speed` sets it for paranoia's reads alone (tracks no database
knows, and the plain read's fallback), where reading slower can recover
sectors a fast read misses. Drives round to speeds of their own: an
Optiarc AD-7740H has two, about 9x and 18x at the disc's outside, and
reads at the slower for anything up to 16x. The log gives the speed each
track was actually read at.

A database that knows a track, none of whose rips match, may hold
another pressing's, whose audio sits a few hundred samples away: madrip
looks within 5 sectors either way, as CUETools does, from the samples at
the track's ends, without reading again (AccurateRip's by their v1
checksums: v2's cannot be shifted so). Without a match the database
contradicts the rip: the track is not verified, unless the other
database vouches for it.

Kept data tracks are checked too: every raw sector's EDC, its own
error-detecting code. A sector that never matches it, read as often as a
read error is, makes the track not exact.

`--verify none` verifies nothing, and asks neither database.

### Metadata

`madrip rip` looks the disc up with each provider in `-m` (default:
`musicbrainz,cdtext`) and tags with the first release that matches the
MusicBrainz disc ID exactly, or the disc's CD-Text. Releases MusicBrainz
finds only by a close TOC are listed by `madrip lookup` and used only when
picked with `--release N`. A provider that fails (no network, say) is
reported and skipped. The tags are those MusicBrainz Picard writes, so the
two agree.

For a disc its ID does not find (or not as the right release),
`--search-artist NAME` and `--search-title TITLE` search MusicBrainz too:
`madrip lookup` lists the releases found with a disc of as many tracks,
after the rest, and `--release N` rips with one. In the window, **Search…**
beside the releases asks for the artist and title (the album's, to start
with) and chooses the first release found.

Each track gets TRACKNUMBER, TRACKTOTAL, its ISRC and the disc's MCN (as
BARCODE); the release's tags replace those, except the ISRC the disc gives,
which is that pressing's own; `-T` tags replace everything.

### Data tracks

An Enhanced CD's data track (its last), or a mixed-mode disc's (its
first), is left alone unless `--data-tracks` (`[output] data-tracks`, or
the settings in the window) says how to keep it:

- `raw`: every 2352-byte sector as on the disc, headers and error
  correction included: a `.bin`, as cdrdao and Redump keep them;
- `iso`: the 2048 bytes of user data of each sector, the file system: an
  `.iso` that mounts (see below). The run-out sectors at the end of a
  Mode 2 track, which hold no user data, are left out;
- `directory`: the files in that file system, copied into a directory,
  named as Rock Ridge or Joliet has them where it does (libcdio's
  libiso9660 reads them).

Each is one file or directory beside the log, named as it with
` - Track NN`, and the log gives its mode, sectors and CRC32.

A raw data track is in the cue sheet, as a `MODE1/2352` or `MODE2/2352`
BINARY file, so that a mixed-mode disc can be burnt back whole; the audio
track after it has its pregap as a `PREGAP`. An Enhanced CD's data track
is in a session of its own, which a cue sheet cannot describe, so it is
left out of it.

A Mac hybrid's data track has an HFS side beside the ISO 9660 one. madrip
can neither move HFS's addresses nor read its files, so such a track is
kept raw, whole, whichever mode was asked for, and the log says so. A track ends where the next
one's pregap starts, so a mixed-mode disc's audio pregap is not taken as
data. Both are read as raw sectors (an ISO is their user data); where
the drive or image cannot give them, the ISO comes from plain reads.

On an Enhanced CD, the file system addresses its sectors from the start
of the disc, not of the track (it is the disc's second session), so the
track's sectors as they are would not mount. madrip moves every address
(volume descriptors, path tables, directories, Rock Ridge, El Torito) to
count from the track, after checking them all, and the log says how many
it moved; raw keeps the sectors as on the disc.

### Editing the metadata

The release's tags can be changed before the rip. In the window, the
album's fields (album artist, album, date, genre) are above the tracks,
and a track's title and artist change with a double-click; choosing a
release fills them again. On the command line, `-T KEY=VALUE` tags every
track and `--track-tag N:KEY=VALUE` one track; an empty value takes the
tag out. The names, the cue sheet and the log take the tags as edited.

Tags that MusicBrainz has a vocabulary for take only its values, as
Picard writes them: GENRE one of its genres (the window offers them as
you type; several with "; " between), RELEASECOUNTRY, RELEASESTATUS,
RELEASETYPE, LANGUAGE (ISO 639-3) and SCRIPT (ISO 15924), DATE as
YYYY[-MM[-DD]], ISRC and MusicBrainz IDs. "Hip Hop" is written "hip hop",
"gb" "GB". The lists are in the source (lib/src/vocab/README.md says how
to bring them up to date), so nothing is fetched for them. CD-Text's
genres become MusicBrainz's ("Rap" is hip hop); those it has none for
(Adult Contemporary, Erotic, Soundtrack, World Music) are left out.

### Cover art

For a MusicBrainz release, madrip fetches its front cover from the Cover
Art Archive, 500 pixels wide by default (`--cover-size` 250, 1200 or
`original`), embeds it in each FLAC (a PICTURE block), Opus
(METADATA_BLOCK_PICTURE) and MP3 (APIC) file, and saves it beside the cue
sheet and log as `cover.jpg` or `cover.png` (`--cover-file NAME`; empty
saves none). `--no-cover-embed` only saves it, `--no-cover-art` leaves it
out; the log says which. A release with no cover there, or one from
CD-Text, has none; a cover that cannot be fetched does not stop the rip.

### File names

Files are named by a template, `-n`, in foobar2000's title formatting
(which Mp3tag largely shares, and MusicBrainz Picard's scripts derive
from): `%field%` for tags, `[...]` for parts that need a field to be there,
`$functions` (`$if`, `$if2`, `$num`, `$left`, `$replace`, ... see
`lib/include/madrip/template.h`), `'...'` for text as it is, and `/`
between directories. The default:

```
$if2(%album artist%,Unknown Artist)/$if2(%album%,Unknown Album)/$if($greater(%totaldiscs%,1),%discnumber%-)%tracknumber%[ - %title%]
```

gives `Five/Invincible/07 - Mr Z.flac`, or `.../2-07 - Title.flac` on the
second disc of a set. A `/` in a tag is only a character; what file systems
refuse (`\ : * ? " < > |`, Windows' reserved names, trailing dots) becomes
`_`. With several formats, each has its own directory: `out/flac/Five/...`.

```sh
madrip rip -n '%artist% - %album%/%tracknumber%. %title%'
madrip rip -n '[%date% - ]%album%/%tracknumber%'
```

MusicBrainz asks for at most one request a second, and madrip keeps to it
across the whole process. Every request shares one curl connection pool,
DNS cache and TLS session cache, so lookups reuse a connection.

### Cue sheet and log

Next to the first track, named by `--album-naming` (default: `%album
artist% - %album%`), madrip writes for each format:

- a cue sheet, when the whole disc was ripped, in the layout EAC calls
  "gaps appended" and players take for a rip of one file per track: each
  pregap at the end of the previous track's file (INDEX 00 in its FILE),
  CATALOG, ISRC, FLAGS, PERFORMER and TITLE, REM GENRE, DATE and DISCID;
  UTF-8 without a byte order mark, lines ending in CR LF. The pregaps come
  from the Q sub-channel (raw P-W if the drive gives it, else formatted
  Q), or from a disc image's own cue sheet;
- a log of what madrip did and found: the drive, the read offset and where
  it came from, paranoia, the disc's IDs, the release, the TOC with its
  pregaps, then for each track its files, how the reading went (errors,
  fixes, skipped sectors), CRC32, AccurateRip result and ReplayGain, and a
  summary. Its last line is a SHA-256 checksum of the rest, which `madrip
  check-log` checks: it shows any change to the log, though as madrip is
  open source it cannot prove a log was not forged on purpose.

`madrip verify ALBUM.cue` checks a rip later, from its files: each track's
audio (FLAC, WAV or raw) against AccurateRip and the CTDB, by `--verify`'s
methods, and against the CRC32s of the rip's log, which shows a file
changed since. The disc's TOC, which the databases' IDs need, comes from
madrip's log beside the cue sheet, or `--log`'s; without one the disc is
taken to be the cue sheet's, which an Enhanced CD is not.
Tracks de-emphasised when written are not checked: their audio is not the
disc's.

### Pre-emphasis

Some discs, mostly of the mid-1980s, were mastered with pre-emphasis: a
treble lift that the player was to undo, which the TOC (or only the Q
sub-channel) flags. Few players undo it from a file, so by default madrip
de-emphasises flagged tracks, with a filter within 0.01 dB of the
standard's 50/15 us curve, and leaves their cue sheet's FLAGS PRE out so
that nothing undoes it twice. `--deemphasis never` keeps them as read,
bit for bit, with FLAGS PRE, for archiving or burning back to CD;
`--deemphasis force` does every track, for discs mastered so but not
flagged. The checksums, and so AccurateRip, are of the audio as read
either way; ReplayGain of the audio as written. The log says what was
done to each track.

### One file for the disc

`--single-file` (or `single-file = true` under `[output]`) writes one file
per format for the whole disc instead of one per track, named as the cue
sheet and log beside it (`--album-naming`): from what is before track 1's
INDEX 01, if anything, to the end of the audio session. Its cue sheet has
one FILE and every track's INDEX 00 and 01 where they are in it. The
tracks are still read and checked one by one: AccurateRip, the log and
the progress are per track; the file is tagged as the album, its gain the
album's. It takes no `-t`.

### Before track 1

Some discs have audio before track 1's INDEX 01, in its pregap: a hidden
track, which players reach only by rewinding from track 1. When track 1
is ripped, madrip reads it too. Audio is ripped as track 0 (`00 - Hidden
track`, by the names), and the cue sheet begins track 1 in its file, at
INDEX 00, as EAC writes it; AccurateRip has no checksums of it. Digital
silence is not kept: the cue sheet says it as track 1's PREGAP. The log
says which.

### ReplayGain

ReplayGain 2.0 is measured with libebur128 (EBU R 128, -18 LUFS
reference): the track gain is tagged when the track is
done, and the album gain, gated over all the tracks together, when the
album is. The peaks tagged are true peaks; `--peak sample` tags sample
peaks, and `--no-replaygain` leaves ReplayGain out.

Opus files carry Opus's own gains instead (RFC 7845): R128_TRACK_GAIN and
R128_ALBUM_GAIN, in 1/256 dB to reach -23 LUFS, which players of Opus
apply; no peaks.

Raw PCM is 16-bit signed, little-endian, interleaved stereo at 44.1 kHz:
the bytes on the disc.

### Configuration file

Each option but `-t`, `--release` and `-T` has a setting in a
configuration file, which the options given override. It is an INI file,
in UTF-8:

```ini
# ~/.config/madrip/madrip.conf
[output]
format = flac,mp3
directory = ~/Music
naming = %album artist%/%album%/%tracknumber% - %title%

[drive]
paranoia = full

[format.flac]
compression-level = 8

[tags]
COMMENT = ripped with madrip
```

`[format.NAME]` holds a format's options (`-O`), `[metadata.NAME]` a
provider's (`-M`), and `[tags]` tags for every rip, which `-T` overrides.
`madrip config` lists every setting with its option, default and what it
is set to; `madrip config set output.format flac,mp3`, `get`, `add` (one
more tag value) and `unset` change it, keeping the rest of the file,
comments included, as it was. A bad value stops madrip, naming the file and
line; an unknown key is a warning.

madrip reads the first of these that is there, and only that one:

1. `madrip.conf` next to the madrip executable, for an install that keeps
   everything in one directory;
2. yours: `$XDG_CONFIG_HOME/madrip/madrip.conf`, else
   `~/.config/madrip/madrip.conf` (`~/Library/Application Support/madrip/`
   on macOS, `%APPDATA%\madrip\` on Windows);
3. the system's: `madrip/madrip.conf` in each of `$XDG_CONFIG_DIRS`
   (`/etc/xdg`), then in the build's configuration directory (`/etc`,
   `/usr/local/etc`); `/Library/Application Support/madrip/` on macOS,
   `%PROGRAMDATA%\madrip\` on Windows.

`madrip config path` says which. `madrip config set` changes that file,
but for the system's: then it writes yours, starting as a copy of it.
`--config FILE` reads another, `--no-config` none. Each `--no-` option has
its opposite (`--replaygain`, `--no-quiet`) to undo the
file's setting.

### The window

`madrip-gui` is madrip in a window (Qt 6 Widgets), over the same library,
settings and configuration file as the command line. Choose a drive, or
open a disc image; **Read disc** reads its table of contents and looks
it up, and the release found by disc ID is chosen (another, or none, can
be). Tick the tracks and **Rip**: each track's row shows how its reading
goes, then what AccurateRip says of it; **Stop** stops. **Settings**
edits the configuration file, a field for each setting and each format's
and provider's options, keeping the rest of the file as it was. Like the
command line, it takes `--config FILE` and `--no-config`.

**Eject** opens the drive's tray (`madrip eject` on the command line).
The window comes back as it was left: its size and place, the split
between the tracks and the log, the columns, and the drive or disc image
chosen last, kept in `window.ini` beside the configuration file
(nothing is kept with `--no-config`). Shortcuts: F5 refresh, Ctrl+O open
an image, Ctrl+R read, Ctrl+Return rip, Esc stop, Ctrl+E eject, Ctrl+,
settings (the platform's own where it has one), F1 about, Ctrl+Q quit;
each button's tool tip says its own.

The release chosen shows its front cover, small, beside it, as the Cover
Art Archive has it (when `[cover] enabled`); the rip fetches its own, at
the size set.

The window speaks the system's language where it has a translation, and
Qt's own dialogs with it; `[gui] language = en` keeps it English, or names
another (`el`). Greek is the first, a draft still to be checked. Only the
window's own text is translated: the settings' descriptions, and the
library's and command line's messages, are English. A language is
`gui/translations/madrip_LANG.ts`, listed in that directory's
`madrip_translations.qrc` and in `gui/meson.build`'s
`translation_languages`; `meson compile madrip-lupdate` brings the .ts
files up to date with the sources, and Qt Linguist edits them. Building
them needs Qt 6's Linguist tools (`qt6-l10n-tools` on Debian), else the
window is built without (`-Dtranslations=enabled` insists on them).

**About** shows madrip's version and the libraries it uses, each with the
version it reports when it runs and its license; **Copy versions** puts
them on the clipboard for a bug report, as `madrip --version` prints them.

Its colours follow the system's light or dark scheme, as it changes;
`[gui] theme = light` or `dark` (Settings, Window) keeps one. Where the
platform does not follow a scheme asked for (many Linux desktops, Qt
before 6.8), the window takes Qt's Fusion style with madrip's palette.

On Linux it installs a desktop entry and its icon under the ID
`io.github.nicosp.madrip`; on Windows both programs carry the icon. The
icon is drawn in `data/icons/madrip.svg` (and `madrip-small.svg`, bolder,
for 16 and 24 px); `data/icons/make-icons.sh` makes the PNGs and the .ico
from them, which are kept in the repository.

## Building

madrip needs Meson 1.3 or newer and a C11 compiler: GCC, Clang or MSVC.
The window needs a C++17 compiler and Qt 6 (Core, Gui, Widgets; Test for
its test), and is built when they are there (`-Dgui=enabled` to insist,
`disabled` to leave it out).

```sh
meson setup build
meson test -C build
meson install -C build
```

`man madrip` has every command and option; `madrip --help` has them in
short.

It uses libcdio (2.3 or newer, the first to follow a cue sheet's FILE
line), libcdio-paranoia, libebur128 and cJSON, and if they are there libFLAC,
libopusenc (and libopus), LAME and libcurl. Each comes
from the system if it is new enough, and otherwise from the wraps in
`subprojects/`, which build them with Meson on Linux, macOS and Windows
(MSVC and MinGW). With libcdio from its wrap, libcdio-paranoia comes from
its wrap too, built against it. On Debian and Ubuntu:

```sh
sudo apt install meson libflac-dev libmp3lame-dev libebur128-dev libcjson-dev \
  libcurl4-openssl-dev
```

To build the libraries from the wraps into a self-contained binary (curl
still from the system, as its wrap would also build OpenSSL; on Windows and
macOS, where it uses the system's TLS, `--wrap-mode=forcefallback` takes it
from its wrap too):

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

### Flatpak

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

## The library

See `lib/include/madrip/madrip.h`. In short:

- everything starts from a context, `madrip_ctx`, which holds all the
  library keeps between calls: the log handler, the HTTP connection pool,
  the User-Agent, caches. The library has no global state of its own;
  what remains is forced by its libraries (libcdio's process-wide log
  handler, which madrip replaces once and routes to the calling context;
  libcurl's counted global set-up). Contexts are independent;
- opaque handles, and nothing printed: errors come back as a status plus a
  message, and log messages go to the context's handler;
- blocking calls, with a progress callback that can cancel; a GUI runs them
  on a worker thread;
- a rip from start to end is one session (`madrip/rip.h`): the formats
  and names, the disc, the metadata lookup (the caller may choose another
  release), AccurateRip and the read offset, every track to every format,
  ReplayGain, the cue sheet and the log, with callbacks for progress,
  messages, cancelling and each track done. It takes plain options;
  libmadrip-app fills them from the settings;
- the audio goes to a sink callback exactly as read, so encoders and the
  analyses are sinks too: a `madrip_writer` encodes one track to several
  outputs at once, and a `madrip_tee` feeds it, the checksums and the
  ReplayGain measurement the same samples;
- MP3 files carry an ID3v2.4 tag with the frames Picard writes, and LAME's
  Info frame, so they play gapless;
- a format is one file in `lib/src/` implementing the interface in
  `lib/src/encoder.h`, and a metadata provider one implementing
  `lib/src/provider.h`.

### libmadrip-app

What madrip's own programs share, the command line and (to come) the
window, is a second library over libmadrip, `libmadrip-app`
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

The bundled libraries' licenses: LAME is LGPL-2.0-or-later, libFLAC,
libogg, libopus and libopusenc are BSD-3-Clause,
libebur128 is MIT (its bundled `sys/queue.h`, used on Windows, is
BSD-3-Clause), cJSON is MIT, libcurl is under the curl license (MIT-style),
and libcdio and libcdio-paranoia are GPL-3.0-or-later.

## License

madrip is copyright the madrip authors, whom `AUTHORS` lists: a
contribution adds its author's name there.

GPL-3.0-or-later. See `COPYING`.
