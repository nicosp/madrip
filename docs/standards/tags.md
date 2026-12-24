# Tags

Containers say how a tag is stored, and mostly not what its name is.
madrip uses the names [MusicBrainz Picard writes](https://picard-docs.musicbrainz.org/en/latest/appendices/tag_mapping.html).
Inside madrip a tag has the name it has in FLAC, the first column below.

- **Vorbis comments** (FLAC, Opus, Ogg Vorbis): that name, as it is.
- **ID3v2.4** (MP3, AIFF, WAV with `tags=true`): the frames below; any
  other is a `TXXX` frame with that name. Text is UTF-8.
- **MP4** (ALAC): the atoms below; any other is a `----` item of
  `com.apple.iTunes` with that name.
- **APEv2** (WavPack): the items below; any other has that name. One that
  APEv2 does not allow as a name is left out.

A tag with several values has a comment for each in Vorbis comments, a
`data` atom for each in MP4, and one text with NULs between them in ID3v2.4
and APEv2.

An empty place means that the rule for any other tag is followed.

| Tag | ID3v2.4 | MP4 | APEv2 |
|---|---|---|---|
| `TRACKNUMBER` | `TRCK`, with `TRACKTOTAL` | `trkn`, with `TRACKTOTAL` | `Track`, with `TRACKTOTAL` |
| `DISCNUMBER` | `TPOS`, with `DISCTOTAL` | `disk`, with `DISCTOTAL` | `Disc`, with `DISCTOTAL` |
| `TITLE` | `TIT2` | `©nam` | `Title` |
| `ARTIST` | `TPE1` | `©ART` | `Artist` |
| `ALBUM` | `TALB` | `©alb` | `Album` |
| `ALBUMARTIST` | `TPE2` | `aART` | `Album Artist` |
| `DATE` | `TDRC` | `©day` | `Year` |
| `ORIGINALDATE` | `TDOR` | `---- "originaldate"` | |
| `ISRC` | `TSRC` | | `ISRC` |
| `LABEL` | `TPUB` | | |
| `COMPOSER` | `TCOM` | `©wrt` | `Composer` |
| `LYRICIST` | `TEXT` | | |
| `GENRE` | `TCON` | `©gen` | `Genre` |
| `ALBUMARTISTSORT` | `TSO2` | `soaa` | |
| `ARTISTSORT` | `TSOP` | `soar` | |
| `ALBUMSORT` | `TSOA` | `soal` | |
| `TITLESORT` | `TSOT` | `sonm` | |
| `MEDIA` | `TMED` | | |
| `DISCSUBTITLE` | `TSST` | | `DiscSubtitle` |
| `LANGUAGE` | `TLAN` | | `Language` |
| `ENCODEDBY` | `TENC` | `©too` | `EncodedBy` |
| `COPYRIGHT` | `TCOP` | `cprt` | `Copyright` |
| `BPM` | `TBPM` | `tmpo` | `BPM` |
| `MUSICBRAINZ_ALBUMID` | `TXXX "MusicBrainz Album Id"` | `---- "MusicBrainz Album Id"` | |
| `MUSICBRAINZ_ARTISTID` | `TXXX "MusicBrainz Artist Id"` | `---- "MusicBrainz Artist Id"` | |
| `MUSICBRAINZ_ALBUMARTISTID` | `TXXX "MusicBrainz Album Artist Id"` | `---- "MusicBrainz Album Artist Id"` | |
| `MUSICBRAINZ_RELEASEGROUPID` | `TXXX "MusicBrainz Release Group Id"` | `---- "MusicBrainz Release Group Id"` | |
| `MUSICBRAINZ_RELEASETRACKID` | `TXXX "MusicBrainz Release Track Id"` | `---- "MusicBrainz Release Track Id"` | |
| `MUSICBRAINZ_DISCID` | `TXXX "MusicBrainz Disc Id"` | `---- "MusicBrainz Disc Id"` | |
| `RELEASECOUNTRY` | `TXXX "MusicBrainz Album Release Country"` | `---- "MusicBrainz Album Release Country"` | |
| `RELEASESTATUS` | `TXXX "MusicBrainz Album Status"` | `---- "MusicBrainz Album Status"` | `MUSICBRAINZ_ALBUMSTATUS` |
| `RELEASETYPE` | `TXXX "MusicBrainz Album Type"` | `---- "MusicBrainz Album Type"` | `MUSICBRAINZ_ALBUMTYPE` |
| `ORIGINALYEAR` | `TXXX "originalyear"` | `---- "originalyear"` | |
| `WRITER` | `TXXX "Writer"` | | |
| `COMMENT` | `COMM` | `©cmt` | `Comment` |
| `GROUPING` | | `©grp` | |
| `LYRICS` | | `©lyr` | |
| `COMPOSERSORT` | | `soco` | |
| `MUSICBRAINZ_TRACKID` | `UFID` of `http://musicbrainz.org` | `---- "MusicBrainz Track Id"` | |
| `MUSICBRAINZ_WORKID` | | `---- "MusicBrainz Work Id"` | |
| `REPLAYGAIN_TRACK_GAIN` | | `---- "replaygain_track_gain"` | |
| `REPLAYGAIN_TRACK_PEAK` | | `---- "replaygain_track_peak"` | |
| `REPLAYGAIN_ALBUM_GAIN` | | `---- "replaygain_album_gain"` | |
| `REPLAYGAIN_ALBUM_PEAK` | | `---- "replaygain_album_peak"` | |
| `BARCODE` | | | `Barcode` |
| `CATALOGNUMBER` | | | `CatalogNumber` |
| `REMIXER` | | | `MixArtist` |
| `WEBSITE` | | | `Weblink` |
| `COMPILATION` | | `cpil` | |
| The front cover | `APIC`, type 3 | `covr` | `Cover Art (Front)` |

`TRCK`, `TPOS`, `Track` and `Disc` are `3/12` when the total is known.
FLAC's cover is a `PICTURE` block, and Opus's and Ogg Vorbis's a
`METADATA_BLOCK_PICTURE` comment: that block in base64.

The tables in the code are in `lib/src/id3.c`, `mp4tags.c` and
`enc_wavpack.c`. A change to them is to be made here too.

## ReplayGain

madrip measures ReplayGain 2.0: loudness by EBU R 128, to a reference of
-18 LUFS. An album's is gated over all its tracks together, not averaged
from theirs.

| Tag | Value |
|---|---|
| `REPLAYGAIN_TRACK_GAIN`, `REPLAYGAIN_ALBUM_GAIN` | `-7.32 dB`: two decimals, always with a point |
| `REPLAYGAIN_TRACK_PEAK`, `REPLAYGAIN_ALBUM_PEAK` | `0.988547`: 1 is full scale; the true peak, or the sample peak if so set |

Opus has its own (RFC 7845, 5.2.1), and madrip writes those in its place:
`R128_TRACK_GAIN` and `R128_ALBUM_GAIN`, whole numbers of 1/256 dB, to a
reference of -23 LUFS: ReplayGain's less 5 dB. It has no peaks.

## WAV and AIFF

Neither has a standard for tags in full. The samples stay where they are
in a file without tags, and the tags come after them:

- **WAV**, only with `tags=true`: first a RIFF `LIST` chunk of type `INFO`,
  with `INAM` (title), `IART` (artist), `IPRD` (album), `IPRT` (track
  number), `ICRD` (date), `IGNR` (genre), `ICMT` (comment), `ICOP`
  (copyright) and `IENG` (engineer), several values joined by `; `; then an
  `id3 ` chunk, a whole ID3v2.4 tag. The `INFO` text is UTF-8, though RIFF
  names no encoding for it.
- **AIFF**: an `ID3 ` chunk, a whole ID3v2.4 tag.
