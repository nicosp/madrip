/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Made by lib/src/make_codes.py from lib/src/codes.txt:
 * do not edit it.
 */

/**
 * @file codes.h
 * What went wrong (MADRIP_E_), or what a rip says (MADRIP_M_), by
 * code: in madrip_error.code and madrip_rip_message.code, the same
 * in every language and every version.  Each is documented with
 * its English text, which the message translates;
 * madrip_code_name() gives its name for a log or a bug report.
 * Later versions add codes at the end; none is renumbered.
 */
#ifndef MADRIP_CODES_H
#define MADRIP_CODES_H

/* clang-format off */

#include <madrip/export.h>

#ifdef __cplusplus
extern "C" {
#endif

/** An error's or a message's code. */
typedef enum madrip_code {
    MADRIP_CODE_NONE = 0, /**< none: no error */
    /** "%s: cannot create" */
    MADRIP_E_FILE_CREATE = 1,
    /** "%s: cannot open" */
    MADRIP_E_FILE_OPEN = 2,
    /** "%s: cannot read" */
    MADRIP_E_FILE_READ = 3,
    /** "%s: cannot write" */
    MADRIP_E_FILE_WRITE = 4,
    /** "%s: cannot replace it" */
    MADRIP_E_FILE_REPLACE = 5,
    /** "%s: cut short or damaged" */
    MADRIP_E_FILE_DAMAGED = 6,
    /** "%s: its audio is not what its MD5 says: the file is damaged" */
    MADRIP_E_FILE_MD5 = 7,
    /** "%s: not a %s file madrip can read" */
    MADRIP_E_FILE_FORMAT = 8,
    /** "%s: not lossless audio madrip can read (a lossy file's audio is not the disc's, and cannot be verified)" */
    MADRIP_E_FILE_NOT_LOSSLESS = 9,
    /** "%s: not CD audio (16-bit stereo at 44100 Hz)" */
    MADRIP_E_FILE_NOT_CD_AUDIO = 10,
    /** "%s: a %s file that does not say how long it is" */
    MADRIP_E_FILE_NO_LENGTH = 11,
    /** "%s: cannot encode" */
    MADRIP_E_ENCODE = 12,
    /** "%s: cannot encode (%s)" */
    MADRIP_E_ENCODER_SAYS = 13,
    /** "%s: too large a file with these tags" */
    MADRIP_E_FILE_TOO_LARGE = 14,
    /** "%s: the header gives the wrong length, and the output cannot be rewound to fix it" */
    MADRIP_E_FILE_REWIND = 15,
    /** "%s is there already: it is not written over" */
    MADRIP_E_EXISTS = 16,
    /** */
    MADRIP_E_EXISTS_MORE = 17,
    /** "%s(): an argument is missing, out of range, or of a size this libmadrip does not know" */
    MADRIP_E_INVALID_ARGUMENTS = 18,
    /** "out of memory" */
    MADRIP_E_NO_MEMORY = 19,
    /** "cancelled" */
    MADRIP_E_CANCELLED = 20,
    /** "%s(): %s() first" */
    MADRIP_E_CALL_FIRST = 21,
    /** "%s needs %s, and this madrip was built without it" */
    MADRIP_E_BUILT_WITHOUT = 22,
    /** "%s is under way: its callbacks may cancel, free or read the session, not change it" */
    MADRIP_E_BUSY = 23,
    /** "the disc is open already" */
    MADRIP_E_ALREADY_OPEN = 24,
    /** "the audio's receiver failed: %s" */
    MADRIP_E_SINK = 25,
    /** "%s: %s answered %ld" */
    MADRIP_E_SERVER_ANSWER = 26,
    /** "%s: the answer is not one madrip can read" */
    MADRIP_E_ANSWER_UNREADABLE = 27,
    /** "%s: the answer is over %u MiB" */
    MADRIP_E_ANSWER_TOO_BIG = 28,
    /** "%s: no answer (%s)" */
    MADRIP_E_NETWORK = 29,
    /** "offline: nothing is asked of the network" */
    MADRIP_E_OFFLINE = 30,
    /** "a search needs an artist or a title" */
    MADRIP_E_SEARCH_EMPTY = 31,
    /** "%s cannot search; musicbrainz can" */
    MADRIP_E_CANNOT_SEARCH = 32,
    /** "CTDB: entry %lu's parity cannot be used" */
    MADRIP_E_CTDB_PARITY = 33,
    /** "the repaired rip, read back, is not the entry's (CRC %08lx, not %08lx)" */
    MADRIP_E_REPAIR_CRC = 34,
    /** "%s: no %s encoder to write it again with" */
    MADRIP_E_REPAIR_ENCODER = 35,
    /** "the files end before the disc's audio does" */
    MADRIP_E_AUDIO_SHORT = 36,
    /** "the CTDB does not know the disc" */
    MADRIP_E_CTDB_UNKNOWN = 37,
    /** "too much is damaged to repair it from entry %lu, or it is not its rip" */
    MADRIP_E_REPAIR_DAMAGED = 38,
    /** "track %d was written de-emphasised: its audio is not the disc's" */
    MADRIP_E_REPAIR_DEEMPHASIS = 39,
    /** "the CTDB has no parity data for this rip's entries" */
    MADRIP_E_REPAIR_NO_PARITY = 40,
    /** "track %d is not where the disc has it" */
    MADRIP_E_REPAIR_PLACE = 41,
    /** "the disc's audio is too short to repair" */
    MADRIP_E_REPAIR_SHORT = 42,
    /** "track %d is not in the cue sheet: repair needs the whole disc's audio" */
    MADRIP_E_REPAIR_WHOLE = 43,
    /** "no CD drive found" */
    MADRIP_E_NO_DRIVE = 44,
    /** "%s did not identify itself" */
    MADRIP_E_DRIVE_UNIDENTIFIED = 45,
    /** "%s is a disc image, not a drive" */
    MADRIP_E_DISC_IMAGE = 46,
    /** "%s: cannot eject" */
    MADRIP_E_EJECT = 47,
    /** "%s: cannot set the read speed" */
    MADRIP_E_SPEED = 48,
    /** "%s: %d sectors are more than the system passes the drive in one command: %ld at most" */
    MADRIP_E_READ_TOO_BIG = 49,
    /** "%s: no disc, or no table of contents" */
    MADRIP_E_NO_DISC = 50,
    /** "%s: the table of contents cannot be used" */
    MADRIP_E_TOC_BAD = 51,
    /** "no audio tracks" */
    MADRIP_E_NO_AUDIO = 52,
    /** "the disc has no track %d" */
    MADRIP_E_NO_TRACK = 53,
    /** "sectors %d to %d are outside the disc, which ends at %d" */
    MADRIP_E_NO_SECTORS = 54,
    /** "track %d has no sectors" */
    MADRIP_E_TRACK_EMPTY = 55,
    /** "track %d holds data, not audio" */
    MADRIP_E_TRACK_NOT_AUDIO = 56,
    /** "track %d holds audio, not data" */
    MADRIP_E_TRACK_NOT_DATA = 57,
    /** "sector %d is not audio: it is a data track's, or in the gap before one" */
    MADRIP_E_SECTOR_NOT_AUDIO = 58,
    /** "%s: reading sectors %d to %d failed" */
    MADRIP_E_READ_SECTORS = 59,
    /** "%s: no CD-Text" */
    MADRIP_E_NO_CDTEXT = 60,
    /** "%s: line %d, "%.*s", is not NAME.KEY=VALUE" */
    MADRIP_E_NAMED_LINE = 61,
    /** "track %d: its raw sectors cannot be read; it can be kept as an ISO" */
    MADRIP_E_DATA_RAW = 62,
    /** "track %d: sector %ld cannot be read" */
    MADRIP_E_DATA_SECTOR = 63,
    /** "track %d: not all its sectors are user data (Mode 2 Form 2?); it can be kept raw" */
    MADRIP_E_DATA_NOT_USER = 64,
    /** "%s: audio and data of 2048-byte sectors in one file" */
    MADRIP_E_DATA_MIXED = 65,
    /** "%s: not an ISO 9660 file system madrip can read" */
    MADRIP_E_ISO = 66,
    /** "more than %u files" */
    MADRIP_E_ISO_FILES = 67,
    /** "%s, line %d: not a cue sheet's line madrip can read" */
    MADRIP_E_CUE_LINE = 68,
    /** "%s: not a cue sheet madrip can read" */
    MADRIP_E_CUE_BAD = 69,
    /** "%s, line %d: madrip does not read this" */
    MADRIP_E_CUE_UNSUPPORTED = 70,
    /** "a cue sheet needs the file of every audio track: track %d's is missing" */
    MADRIP_E_CUE_MISSING = 71,
    /** "track 0, but no audio before the first track's INDEX 01" */
    MADRIP_E_CUE_TRACK0 = 72,
    /** "not one of madrip's logs" */
    MADRIP_E_LOG_NOT_OURS = 73,
    /** "the cue sheet and the log do not agree on track %d" */
    MADRIP_E_LOG_CUE = 74,
    /** "the files end before track %d does" */
    MADRIP_E_FILES_SHORT = 75,
    /** "%s: a track too long for its file" */
    MADRIP_E_TRACK_TOO_LONG = 76,
    /** "%s: the picture cannot be stored" */
    MADRIP_E_PICTURE = 77,
    /** ""%s" is not a tag's name: printable ASCII, without '='" */
    MADRIP_E_TAG_NAME = 78,
    /** "%s: "%s" is not one of MusicBrainz's genres" */
    MADRIP_E_TAG_GENRE = 79,
    /** "%s: "%s" is not one of MusicBrainz's countries (ISO 3166-1, XW, XE)" */
    MADRIP_E_TAG_COUNTRY = 80,
    /** "%s: "%s" is not one of MusicBrainz's release statuses" */
    MADRIP_E_TAG_STATUS = 81,
    /** "%s: "%s" is not one of MusicBrainz's release types" */
    MADRIP_E_TAG_TYPE = 82,
    /** "%s: "%s" is not an ISO 639-3 language" */
    MADRIP_E_TAG_LANGUAGE = 83,
    /** "%s: "%s" is not an ISO 15924 script" */
    MADRIP_E_TAG_SCRIPT = 84,
    /** */
    MADRIP_E_TAG_DATE = 85,
    /** */
    MADRIP_E_TAG_YEAR = 86,
    /** */
    MADRIP_E_TAG_ISRC = 87,
    /** */
    MADRIP_E_TAG_MBID = 88,
    /** "not on this system, or in this build" */
    MADRIP_E_WATCH_UNAVAILABLE = 89,
    /** "cannot listen to %s" */
    MADRIP_E_WATCH_LISTEN = 90,
    /** "the kernel does not poll %s (its events_poll_msecs is 0)" */
    MADRIP_E_WATCH_POLL = 91,
    /** "cannot start watching the drives" */
    MADRIP_E_WATCH_START = 92,
    /** "discs put in cannot be noticed (%s)" */
    MADRIP_E_WATCH_NONE = 93,
    /** "%s: %s is %d to %d, not "%s"" */
    MADRIP_E_OPTION_RANGE = 94,
    /** "%s: %s is true or false, not "%s"" */
    MADRIP_E_OPTION_BOOL = 95,
    /** "%s has no option "%s"" */
    MADRIP_E_OPTION_UNKNOWN = 96,
    /** "%s: %s is an http:// or https:// URL, not "%s"" */
    MADRIP_E_OPTION_URL = 97,
    /** "%s: %s is one of %s, not "%s"" */
    MADRIP_E_OPTION_CHOICE = 98,
    /** "the read offset is -%d to %d samples, not %d" */
    MADRIP_E_OFFSET_RANGE = 99,
    /** "passes: %d to %d reads that agree, not %d" */
    MADRIP_E_PASSES = 100,
    /** ""%s" is not a list of names" */
    MADRIP_E_BAD_LIST = 101,
    /** "%s is listed twice" */
    MADRIP_E_LISTED_TWICE = 102,
    /** "unknown format "%s"" */
    MADRIP_E_UNKNOWN_FORMAT = 103,
    /** "unknown metadata provider "%s"" */
    MADRIP_E_UNKNOWN_PROVIDER = 104,
    /** ""%.*s" is not a way to verify: accuraterip or ctdb" */
    MADRIP_E_UNKNOWN_VERIFY = 105,
    /** "standard output takes one format" */
    MADRIP_E_STDOUT_ONE = 106,
    /** "standard output takes one %s track, or several of pcm" */
    MADRIP_E_STDOUT_TRACKS = 107,
    /** "%s files cannot be written to standard output" */
    MADRIP_E_STDOUT_FORMAT = 108,
    /** "one file holds the whole disc: track %d cannot be left out" */
    MADRIP_E_SINGLE_FILE_ALL = 109,
    /** "track %d is a data track, which data_tracks raw or iso keeps" */
    MADRIP_E_TRACK_DATA_OPTION = 110,
    /** "%s without its %s" */
    MADRIP_E_TEMPLATE_UNMATCHED = 111,
    /** "%%%%: a field without its name" */
    MADRIP_E_TEMPLATE_EMPTY_FIELD = 112,
    /** "$ must start a function, as $name(...); '$' is a dollar sign" */
    MADRIP_E_TEMPLATE_DOLLAR = 113,
    /** "no function is called $%s" */
    MADRIP_E_TEMPLATE_FUNCTION = 114,
    /** "$%s takes %u argument, not %lu" */
    MADRIP_E_TEMPLATE_ARGUMENTS = 115,
    /** "$%s takes %u to %u arguments, not %lu" */
    MADRIP_E_TEMPLATE_ARGUMENT_RANGE = 116,
    /** "$%s takes an odd number of arguments, %u to %u, not %lu" */
    MADRIP_E_TEMPLATE_ODD_ARGUMENTS = 117,
    /** */
    MADRIP_M_C2_REREAD = 118,
    /** */
    MADRIP_M_CACHE = 119,
    /** "no release matches the disc ID, only close ones: none is used unless one is chosen" */
    MADRIP_M_CLOSE_RELEASES = 120,
    /** "cover art: %dx%d %s, from the Cover Art Archive" */
    MADRIP_M_COVER = 121,
    /** "cover art: not a JPEG or PNG image; going on without it" */
    MADRIP_M_COVER_NOT_IMAGE = 122,
    /** "track %d, data, is not kept: the audio goes to standard output" */
    MADRIP_M_DATA_STDOUT = 123,
    /** "track %d, data, is not read in a test" */
    MADRIP_M_DATA_TEST = 124,
    /** "%s does not know this disc yet" */
    MADRIP_M_DB_UNKNOWN_DISC = 125,
    /** "%s; the rip cannot be checked by it" */
    MADRIP_M_DB_UNREACHABLE = 126,
    /** */
    MADRIP_M_DIFFERED = 127,
    /** */
    MADRIP_M_DIFFERED_PARANOIA = 128,
    /** */
    MADRIP_M_EDC = 129,
    /** */
    MADRIP_M_EXHAUSTED_PARANOIA = 130,
    /** */
    MADRIP_M_EXHAUSTED_PLAIN = 131,
    /** "track %d: its plain reads do not agree often enough: read with paranoia" */
    MADRIP_M_FALLBACK = 132,
    /** "track %d: the drive's C2 pointers flag sectors: read with paranoia" */
    MADRIP_M_FALLBACK_C2 = 133,
    /** "%s is there already: kept" */
    MADRIP_M_FILE_KEPT = 134,
    /** "track %d: its first read was %+d samples off the reads kept" */
    MADRIP_M_FIRST_READ_SHIFT = 135,
    /** "track %d has an HFS side (a Mac hybrid): kept as an ISO, which mounts as either side" */
    MADRIP_M_HFS = 136,
    /** "track %d has an HFS side (a Mac hybrid) that is not where its partition map says: it is kept raw" */
    MADRIP_M_HFS_RAW = 137,
    /** "a hidden track before track 1: %02d:%02d.%02d of audio: ripped as track 0" */
    MADRIP_M_HTOA = 138,
    /** "before track 1, %02d:%02d.%02d of digital silence: the cue sheet's PREGAP" */
    MADRIP_M_HTOA_SILENCE = 139,
    /** "track %d: its files could not be copied out (%s): kept as an ISO" */
    MADRIP_M_ISO_KEPT = 140,
    /** "reading at most %d sectors at a time (this drive's own setting)" */
    MADRIP_M_MAX_READ = 141,
    /** "this drive's own max-read: %s" */
    MADRIP_M_MAX_READ_BAD = 142,
    /** "MusicBrainz does not know this disc's ID; it can be added to its release there: %s" */
    MADRIP_M_MUSICBRAINZ_UNKNOWN = 143,
    /** "track %d: no %d of its %zu reads agree: the last kept, which is not exact" */
    MADRIP_M_NO_AGREEMENT = 144,
    /** "only some tracks were ripped, so there is no cue sheet" */
    MADRIP_M_NO_CUE = 145,
    /** "%s: not asked, offline" */
    MADRIP_M_OFFLINE = 146,
    /** "read offset %+d samples (AccurateRip's list, %u submission)" */
    MADRIP_M_OFFSET_ACCURATERIP = 147,
    /** "read offset %+d samples (this drive's own setting)" */
    MADRIP_M_OFFSET_DRIVE = 148,
    /** */
    MADRIP_M_OFFSET_FOUND = 149,
    /** "read offset: AccurateRip's list of drives not asked, offline" */
    MADRIP_M_OFFSET_OFFLINE = 150,
    /** "other pressings give other offsets too: %s; another disc tells them apart" */
    MADRIP_M_OFFSET_OTHERS = 151,
    /** "the drive's read offset is unknown, so the rip uses 0 and AccurateRip will not match: give it, or rip a disc AccurateRip knows to find it" */
    MADRIP_M_OFFSET_UNKNOWN = 152,
    /** "track %d: its plain read is not as the databases' rips: read again after the disc's first pass" */
    MADRIP_M_PLAIN_MISMATCH = 153,
    /** "%s; the cue sheet will lack the pregaps" */
    MADRIP_M_PREGAPS_FAILED = 154,
    /** "%s: %s; going on without it" */
    MADRIP_M_PROVIDER_FAILED = 155,
    /** */
    MADRIP_M_READS_REMOVED = 156,
    /** "track %d: read the same %d times (CRC32 %08X)" */
    MADRIP_M_READ_SAME = 157,
    /** "track %d: %<PRId64> samples repaired from the CTDB's parity data: verified" */
    MADRIP_M_REPAIRED = 158,
    /** "track %d: %<PRId64> samples repaired from the CTDB's parity data, but it is still not verified" */
    MADRIP_M_REPAIRED_UNVERIFIED = 159,
    /** "the CTDB contradicts some tracks: repairing them from its parity data" */
    MADRIP_M_REPAIRING = 160,
    /** "the repair failed: %s" */
    MADRIP_M_REPAIR_FAILED = 161,
    /** "the CTDB contradicts some tracks; the rip is not all lossless, so it is not repaired" */
    MADRIP_M_REPAIR_LOSSY = 162,
    /** "no repair: %s" */
    MADRIP_M_REPAIR_NONE = 163,
    /** "repair: not needed: an entry's rips are this rip" */
    MADRIP_M_REPAIR_NOT_NEEDED = 164,
    /** */
    MADRIP_M_RUN_OUT = 165,
    /** */
    MADRIP_M_SECURE_PARANOIA = 166,
    /** */
    MADRIP_M_SECURE_PLAIN = 167,
    /** */
    MADRIP_M_SKIPPED = 168,
    /** "track %d: %d of its %zu reads give CRC32 %08X, the one kept; the others differ" */
    MADRIP_M_SOME_AGREE = 169,
    /** "track %d: other audio, read to space its reads: %s" */
    MADRIP_M_SPACER_FAILED = 170,
    /** "%s; reading at the drive's own speed" */
    MADRIP_M_SPEED_FAILED = 171,
    /** "standard output cannot be tagged afterwards: the ReplayGain is only shown" */
    MADRIP_M_STDOUT_REPLAYGAIN = 172,
    /** "track %d: kept from the rip before: its files are there, their audio as the databases' rips" */
    MADRIP_M_TRACK_KEPT = 173,
    /** "track %d is not verified: a database knows it, and none of its rips matches" */
    MADRIP_M_TRACK_MISMATCH = 174,
    /** "track %d is not verified: no database asked, offline" */
    MADRIP_M_TRACK_OFFLINE = 175,
    /** "track %d is not verified: no database could be asked" */
    MADRIP_M_TRACK_UNASKED = 176,
    /** "track %d is not verified: no database knows it" */
    MADRIP_M_TRACK_UNKNOWN = 177,
    /** "%s: outside the cue sheet's directory, so it is not repaired" */
    MADRIP_E_REPAIR_OUTSIDE = 178,
    /** "%s is busy: it is not to be asked again for %ld seconds" */
    MADRIP_E_SERVER_BUSY = 179,
    /** "CTDB: entry %lu's parity is not at an https address: %s" */
    MADRIP_E_CTDB_PARITY_HTTP = 180,
} madrip_code;
/* clang-format on */

/** The name of @p code, for a log or a bug report:
 * "cue-track-order" for MADRIP_E_CUE_TRACK_ORDER; NULL for one this
 * libmadrip does not know. */
MADRIP_API const char *madrip_code_name(madrip_code code);

#ifdef __cplusplus
}
#endif

#endif
