# Standards and formats

What madrip reads and writes, where each is specified, and which file has
the code. Where there is a standard, this page only points to it. Where
there is none, or programs differ from it, a page here says what madrip
does:

- [cue-sheets.md](cue-sheets.md): cue sheets, as madrip writes them and as
  `madrip verify` and `madrip repair` read them;
- [databases.md](databases.md): AccurateRip, the CUETools database, and
  the disc IDs of these, MusicBrainz and freedb;
- [tags.md](tags.md): the names of tags in each format, ReplayGain's, and
  the tags of WAV and AIFF files.

Some of the standards are sold, not published. The links to those are to
their publishers' pages.

## The disc

| What | Specified in | In madrip |
|---|---|---|
| Audio CD: 44.1 kHz 16-bit stereo, 588 samples a sector, 75 sectors a second; the Q sub-channel; pre-emphasis (50/15 µs) | The Red Book, [IEC 60908](https://webstore.iec.ch/en/publication/3885) (sold) | `pregap.c`, `deemphasis.c` |
| CD-ROM sectors: their modes and the EDC | [ECMA-130](https://ecma-international.org/publications-and-standards/standards/ecma-130/), the same as ISO/IEC 10149 (the Yellow Book) | `data.c` |
| Mode 2 Form 1 and 2 sectors | The CD-ROM XA specification (Philips and Sony; not published). [MMC](https://www.13thmonkey.org/documentation/SCSI/mmc6r02g.pdf) gives their layout | `data.c` |
| ISRC, a recording's code | ISO 3901, kept by the [ISRC agency](https://isrc.ifpi.org/) | `toc.c`; read by libcdio |

madrip does not check or use a CD-ROM sector's ECC (ECMA-130, 14.5 and
14.6), only its EDC. The drive has used the ECC already.

**Through [libcdio](https://github.com/libcdio/libcdio-C)**, and not in
madrip's own code: the commands to the drive
([MMC](https://www.13thmonkey.org/documentation/SCSI/mmc6r02g.pdf), a T10
standard, this one a draft of MMC-6), CD-Text, and disc images opened as
discs (cue sheets, cdrdao's TOC files, Nero's NRG). libcdio's manual says
what it takes of each.

## File systems of data tracks

| What | Specified in | In madrip |
|---|---|---|
| ISO 9660 | [ECMA-119](https://ecma-international.org/publications-and-standards/standards/ecma-119/) | `iso.c`, and libiso9660 (of libcdio) |
| Joliet: names in Unicode | [Joliet Specification](https://pismotec.com/cfs/jolspec.html), Microsoft, 1995 | the same |
| Rock Ridge: POSIX names and attributes, in SUSP's fields | [RRIP, IEEE P1282 draft](https://web.archive.org/web/2017/http://www.ymi.com/ymi/sites/default/files/pdf/Rockridge.pdf); [SUSP, IEEE P1281 draft](https://web.archive.org/web/2017/http://www.ymi.com/ymi/sites/default/files/pdf/Systems%20Use%20P1281.pdf) | the same |

`iso.c` moves a later session's addresses to count from its track: those of
the volume descriptors, path tables, directories, SUSP's continuation areas
(CE) and El Torito's boot catalogue. It does not change file contents.

## Audio files

| What | Specified in | In madrip |
|---|---|---|
| FLAC | [RFC 9639](https://www.rfc-editor.org/rfc/rfc9639) | `enc_flac.c`, with libFLAC |
| ALAC | [Apple's reference code and notes](https://github.com/macosforge/alac) | `alac.c`, madrip's own |
| M4A, the file ALAC is in | [QuickTime File Format](https://developer.apple.com/documentation/quicktime-file-format/metadata_item_list_atom), for the tags; ISO/IEC 14496-12 and 14496-14 (sold) | `enc_alac.c`, `mp4tags.c` |
| WavPack | [WavPack 5 File Format](https://www.wavpack.com/WavPack5FileFormat.pdf) | `enc_wavpack.c`, with libwavpack |
| Opus | [RFC 6716](https://www.rfc-editor.org/rfc/rfc6716), and [RFC 7845](https://www.rfc-editor.org/rfc/rfc7845) in Ogg | `enc_opus.c`, with libopusenc |
| Ogg | [RFC 3533](https://www.rfc-editor.org/rfc/rfc3533) | `enc_opus.c`; the application library's `tagfile.c` |
| MP3 | ISO/IEC 11172-3 (sold) | `enc_mp3.c`, with LAME |
| WAV | [Microsoft and IBM's RIFF WAVE](https://www.mmsp.ece.mcgill.ca/Documents/AudioFormats/WAVE/WAVE.html), `WAVE_FORMAT_EXTENSIBLE` read too | `enc_pcm.c`, `ripfiles.c` |
| AIFF | [Apple's AIFF 1.3](https://www.mmsp.ece.mcgill.ca/Documents/AudioFormats/AIFF/AIFF.html); AIFF-C is not read | `enc_pcm.c`, `ripfiles.c` |

## Tags and loudness

| What | Specified in | In madrip |
|---|---|---|
| Vorbis comments (FLAC, Opus, Ogg Vorbis) | [Xiph.Org's specification](https://xiph.org/vorbis/doc/v-comment.html) | `enc_flac.c`, `enc_opus.c`, `tagfile.c` |
| ID3v2.4 (MP3, WAV, AIFF) | [Structure](https://mutagen-specs.readthedocs.io/en/latest/id3/id3v2.4.0-structure.html) and [frames](https://mutagen-specs.readthedocs.io/en/latest/id3/id3v2.4.0-frames.html) (copies of id3.org's) | `id3.c` |
| APEv2 (WavPack) | [Hydrogenaudio's page](https://wiki.hydrogenaud.io/index.php?title=APEv2_specification) | `enc_wavpack.c`, with libwavpack; `tagfile.c` |
| Loudness | [EBU R 128](https://tech.ebu.ch/docs/r/r128.pdf), measured as [ITU-R BS.1770](https://www.itu.int/rec/R-REC-BS.1770) says | `replaygain.c`, with libebur128 |
| ReplayGain 2.0 | [Hydrogenaudio's page](https://wiki.hydrogenaud.io/index.php?title=ReplayGain_2.0_specification) | `replaygain.c` |

What the tags are called in each is in [tags.md](tags.md).

## Values, checksums and the network

| What | Specified in | In madrip |
|---|---|---|
| Countries, languages, scripts | ISO 3166-1, [ISO 639-3](https://iso639-3.sil.org/), [ISO 15924](https://www.unicode.org/iso15924/), as MusicBrainz has them | `vocab.c` |
| CRC-32 (zlib's) | [RFC 1952, section 8](https://www.rfc-editor.org/rfc/rfc1952) | `checksum.c` |
| MD5, WavPack's audio checksum | [RFC 1321](https://www.rfc-editor.org/rfc/rfc1321) | `md5.c` |
| SHA-1 (MusicBrainz's disc ID), SHA-256 (the log's checksum) | [FIPS 180-4](https://csrc.nist.gov/pubs/fips/180-4/upd1/final) | `discid.c`, `report.c` |
| UTF-8; URLs' escapes | [RFC 3629](https://www.rfc-editor.org/rfc/rfc3629); [RFC 3986](https://www.rfc-editor.org/rfc/rfc3986) | throughout; `http.c` |
| Releases, covers | [MusicBrainz API](https://musicbrainz.org/doc/MusicBrainz_API), [Cover Art Archive API](https://musicbrainz.org/doc/Cover_Art_Archive/API) | `prov_musicbrainz.c`, `cover.c` |

The files named here are in `lib/src/`, but for `tagfile.c`, in `app/src/`.
