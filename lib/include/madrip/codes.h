/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Made by lib/src/make_codes.py from lib/src/codes.txt: do not
 * edit it.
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
    /** "no CD drive found" */
    MADRIP_E_NO_DRIVE = 35,
    /** "%s did not identify itself" */
    MADRIP_E_DRIVE_UNIDENTIFIED = 36,
    /** "%s is a disc image, not a drive" */
    MADRIP_E_DISC_IMAGE = 37,
    /** "%s: cannot eject" */
    MADRIP_E_EJECT = 38,
    /** "%s: cannot set the read speed" */
    MADRIP_E_SPEED = 39,
    /** "%s: %d sectors are more than the system passes the drive in one command: %ld at most" */
    MADRIP_E_READ_TOO_BIG = 40,
    /** "%s: no disc, or no table of contents" */
    MADRIP_E_NO_DISC = 41,
    /** "%s: the table of contents cannot be used" */
    MADRIP_E_TOC_BAD = 42,
    /** "no audio tracks" */
    MADRIP_E_NO_AUDIO = 43,
    /** "the disc has no track %d" */
    MADRIP_E_NO_TRACK = 44,
    /** "sectors %d to %d are outside the disc, which ends at %d" */
    MADRIP_E_NO_SECTORS = 45,
    /** "track %d has no sectors" */
    MADRIP_E_TRACK_EMPTY = 46,
    /** "track %d holds data, not audio" */
    MADRIP_E_TRACK_NOT_AUDIO = 47,
    /** "track %d holds audio, not data" */
    MADRIP_E_TRACK_NOT_DATA = 48,
    /** "sector %d is not audio: it is a data track's, or in the gap before one" */
    MADRIP_E_SECTOR_NOT_AUDIO = 49,
    /** "%s: reading sectors %d to %d failed" */
    MADRIP_E_READ_SECTORS = 50,
    /** "%s: no CD-Text" */
    MADRIP_E_NO_CDTEXT = 51,
    /** "%s: line %d, "%.*s", is not NAME.KEY=VALUE" */
    MADRIP_E_NAMED_LINE = 52,
    /** "track %d: its raw sectors cannot be read; it can be kept as an ISO" */
    MADRIP_E_DATA_RAW = 53,
    /** "track %d: sector %ld cannot be read" */
    MADRIP_E_DATA_SECTOR = 54,
    /** "track %d: not all its sectors are user data (Mode 2 Form 2?); it can be kept raw" */
    MADRIP_E_DATA_NOT_USER = 55,
    /** "%s: audio and data of 2048-byte sectors in one file" */
    MADRIP_E_DATA_MIXED = 56,
    /** "%s: not an ISO 9660 file system madrip can read" */
    MADRIP_E_ISO = 57,
    /** "more than %u files" */
    MADRIP_E_ISO_FILES = 58,
    /** "%s, line %d: not a cue sheet's line madrip can read" */
    MADRIP_E_CUE_LINE = 59,
    /** "%s: not a cue sheet madrip can read" */
    MADRIP_E_CUE_BAD = 60,
    /** "%s, line %d: madrip does not read this" */
    MADRIP_E_CUE_UNSUPPORTED = 61,
    /** "a cue sheet needs the file of every audio track: track %d's is missing" */
    MADRIP_E_CUE_MISSING = 62,
    /** "track 0, but no audio before the first track's INDEX 01" */
    MADRIP_E_CUE_TRACK0 = 63,
    /** "not one of madrip's logs" */
    MADRIP_E_LOG_NOT_OURS = 64,
    /** "the cue sheet and the log do not agree on track %d" */
    MADRIP_E_LOG_CUE = 65,
    /** "the files end before track %d does" */
    MADRIP_E_FILES_SHORT = 66,
    /** "%s: a track too long for its file" */
    MADRIP_E_TRACK_TOO_LONG = 67,
    /** "%s: the picture cannot be stored" */
    MADRIP_E_PICTURE = 68,
    /** ""%s" is not a tag's name: printable ASCII, without '='" */
    MADRIP_E_TAG_NAME = 69,
    /** "%s: "%s" is not one of MusicBrainz's genres" */
    MADRIP_E_TAG_GENRE = 70,
    /** "%s: "%s" is not one of MusicBrainz's countries (ISO 3166-1, XW, XE)" */
    MADRIP_E_TAG_COUNTRY = 71,
    /** "%s: "%s" is not one of MusicBrainz's release statuses" */
    MADRIP_E_TAG_STATUS = 72,
    /** "%s: "%s" is not one of MusicBrainz's release types" */
    MADRIP_E_TAG_TYPE = 73,
    /** "%s: "%s" is not an ISO 639-3 language" */
    MADRIP_E_TAG_LANGUAGE = 74,
    /** "%s: "%s" is not an ISO 15924 script" */
    MADRIP_E_TAG_SCRIPT = 75,
    /** */
    MADRIP_E_TAG_DATE = 76,
    /** */
    MADRIP_E_TAG_YEAR = 77,
    /** */
    MADRIP_E_TAG_ISRC = 78,
    /** */
    MADRIP_E_TAG_MBID = 79,
    /** "not on this system, or in this build" */
    MADRIP_E_WATCH_UNAVAILABLE = 80,
    /** "cannot listen to %s" */
    MADRIP_E_WATCH_LISTEN = 81,
    /** "the kernel does not poll %s (its events_poll_msecs is 0)" */
    MADRIP_E_WATCH_POLL = 82,
    /** "cannot start watching the drives" */
    MADRIP_E_WATCH_START = 83,
    /** "discs put in cannot be noticed (%s)" */
    MADRIP_E_WATCH_NONE = 84,
    /** "%s: %s is %d to %d, not "%s"" */
    MADRIP_E_OPTION_RANGE = 85,
    /** "%s: %s is true or false, not "%s"" */
    MADRIP_E_OPTION_BOOL = 86,
    /** "%s has no option "%s"" */
    MADRIP_E_OPTION_UNKNOWN = 87,
    /** "%s: %s is an http:// or https:// URL, not "%s"" */
    MADRIP_E_OPTION_URL = 88,
    /** "%s: %s is one of %s, not "%s"" */
    MADRIP_E_OPTION_CHOICE = 89,
    /** "the read offset is -%d to %d samples, not %d" */
    MADRIP_E_OFFSET_RANGE = 90,
    /** "passes: %d to %d reads that agree, not %d" */
    MADRIP_E_PASSES = 91,
    /** ""%s" is not a list of names" */
    MADRIP_E_BAD_LIST = 92,
    /** "%s is listed twice" */
    MADRIP_E_LISTED_TWICE = 93,
    /** "unknown format "%s"" */
    MADRIP_E_UNKNOWN_FORMAT = 94,
    /** "unknown metadata provider "%s"" */
    MADRIP_E_UNKNOWN_PROVIDER = 95,
    /** ""%.*s" is not a way to verify: accuraterip or ctdb" */
    MADRIP_E_UNKNOWN_VERIFY = 96,
    /** "standard output takes one format" */
    MADRIP_E_STDOUT_ONE = 97,
    /** "standard output takes one %s track, or several of pcm" */
    MADRIP_E_STDOUT_TRACKS = 98,
    /** "%s files cannot be written to standard output" */
    MADRIP_E_STDOUT_FORMAT = 99,
    /** "one file holds the whole disc: track %d cannot be left out" */
    MADRIP_E_SINGLE_FILE_ALL = 100,
    /** "track %d is a data track, which data_tracks raw or iso keeps" */
    MADRIP_E_TRACK_DATA_OPTION = 101,
    /** "%s without its %s" */
    MADRIP_E_TEMPLATE_UNMATCHED = 102,
    /** "%%%%: a field without its name" */
    MADRIP_E_TEMPLATE_EMPTY_FIELD = 103,
    /** "$ must start a function, as $name(...); '$' is a dollar sign" */
    MADRIP_E_TEMPLATE_DOLLAR = 104,
    /** "no function is called $%s" */
    MADRIP_E_TEMPLATE_FUNCTION = 105,
    /** "$%s takes %u argument, not %lu" */
    MADRIP_E_TEMPLATE_ARGUMENTS = 106,
    /** "$%s takes %u to %u arguments, not %lu" */
    MADRIP_E_TEMPLATE_ARGUMENT_RANGE = 107,
    /** "$%s takes an odd number of arguments, %u to %u, not %lu" */
    MADRIP_E_TEMPLATE_ODD_ARGUMENTS = 108,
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
