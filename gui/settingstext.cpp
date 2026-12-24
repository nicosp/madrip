/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "settingstext.h"

#include <QCoreApplication>

namespace {

struct Text {
    const char *id;
    const char *label;
    const char *help; /* or null */
};

struct Choice {
    const char *id;
    const char *value;
    const char *text;
};

const Text texts[] = {
    /* Files */
    {"output/directory", QT_TRANSLATE_NOOP("SettingsText", "Save rips in"),
     QT_TRANSLATE_NOOP("SettingsText", "With several formats, each gets a folder of its own in it.")},
    {"output/overwrite", QT_TRANSLATE_NOOP("SettingsText", "Write over files that are there already"),
     QT_TRANSLATE_NOOP("SettingsText", "Otherwise the window asks first.")},
    {"output/resume", QT_TRANSLATE_NOOP("SettingsText", "Go on with a rip that was stopped"),
     QT_TRANSLATE_NOOP("SettingsText", "Keeps the tracks already ripped, if a database confirms them, and "
                                       "rips the rest.")},
    {"output/single-file", QT_TRANSLATE_NOOP("SettingsText", "One file for the whole disc"),
     QT_TRANSLATE_NOOP("SettingsText", "Instead of a file for each track.")},
    {"output/data-tracks", QT_TRANSLATE_NOOP("SettingsText", "Data tracks"),
     QT_TRANSLATE_NOOP("SettingsText", "What to keep of a disc that has files as well as music.")},
    {"output/deemphasis", QT_TRANSLATE_NOOP("SettingsText", "Pre-emphasis"),
     QT_TRANSLATE_NOOP("SettingsText", "Some early CDs were mastered with more treble, for the player to "
                                       "take out.")},
    {"output/after", QT_TRANSLATE_NOOP("SettingsText", "Run after each rip"),
     QT_TRANSLATE_NOOP("SettingsText", "A command for the system's shell. It finds the rip's folder in "
                                       "MADRIP_DIR, and more in its other variables.")},

    /* Formats and Naming */
    {"output/format", QT_TRANSLATE_NOOP("SettingsText", "Formats"), nullptr},
    {"output/naming", QT_TRANSLATE_NOOP("SettingsText", "Tracks"), nullptr},
    {"output/album-naming", QT_TRANSLATE_NOOP("SettingsText", "Cue sheet and log"), nullptr},

    /* Tags and cover */
    {"cover/enabled", QT_TRANSLATE_NOOP("SettingsText", "Get the front cover"),
     QT_TRANSLATE_NOOP("SettingsText", "From the Cover Art Archive, for the release chosen.")},
    {"cover/size", QT_TRANSLATE_NOOP("SettingsText", "Size"), nullptr},
    {"cover/embed", QT_TRANSLATE_NOOP("SettingsText", "Put it in each file"),
     QT_TRANSLATE_NOOP("SettingsText", "In the formats that can hold one.")},
    {"cover/file", QT_TRANSLATE_NOOP("SettingsText", "Save it also as"),
     QT_TRANSLATE_NOOP("SettingsText", "A file's name, without .jpg or .png, beside the cue sheet and "
                                       "log.")},
    {"replaygain/enabled", QT_TRANSLATE_NOOP("SettingsText", "Measure ReplayGain"),
     QT_TRANSLATE_NOOP("SettingsText", "Tags that let players play every album as loud as the others. The "
                                       "audio is not changed.")},
    {"replaygain/peak", QT_TRANSLATE_NOOP("SettingsText", "Peak"), nullptr},

    /* Drive */
    {"drive/device", QT_TRANSLATE_NOOP("SettingsText", "Drive or disc image"),
     QT_TRANSLATE_NOOP("SettingsText", "Read when no drive has been chosen in the window.")},
    {"drive/offset", QT_TRANSLATE_NOOP("SettingsText", "Read offset"),
     QT_TRANSLATE_NOOP("SettingsText", "In samples. Automatic takes it from AccurateRip's list of drives, "
                                       "or finds it from the disc.")},
    {"drive/speed", QT_TRANSLATE_NOOP("SettingsText", "Reading speed"),
     QT_TRANSLATE_NOOP("SettingsText", "In times a CD's own speed. Drives use the nearest they have.")},
    {"drive/plain-first", QT_TRANSLATE_NOOP("SettingsText", "Try a fast read first"),
     QT_TRANSLATE_NOOP("SettingsText", "Only for tracks a database knows, which shows whether the fast "
                                       "read was right. If not, the track is read again with care.")},
    {"drive/secure-read", QT_TRANSLATE_NOOP("SettingsText", "Tracks not confirmed"),
     QT_TRANSLATE_NOOP("SettingsText", "How to read a track again that no database confirms.")},
    {"drive/passes", QT_TRANSLATE_NOOP("SettingsText", "Reads that must agree"),
     QT_TRANSLATE_NOOP("SettingsText", "Automatic is two when reading again and comparing, one with "
                                       "paranoia.")},
    {"drive/paranoia", QT_TRANSLATE_NOOP("SettingsText", "Paranoia"),
     QT_TRANSLATE_NOOP("SettingsText", "How closely paranoia, the careful way of reading, checks what the "
                                       "drive gives.")},
    {"drive/paranoia-speed", QT_TRANSLATE_NOOP("SettingsText", "Paranoia's speed"),
     QT_TRANSLATE_NOOP("SettingsText", "A slower one can read damaged spots better.")},
    {"drive/retries", QT_TRANSLATE_NOOP("SettingsText", "Tries at a bad spot"), nullptr},

    /* Metadata */
    {"metadata/providers", QT_TRANSLATE_NOOP("SettingsText", "Look discs up in"), nullptr},
    {"metadata.musicbrainz/fuzzy", QT_TRANSLATE_NOOP("SettingsText", "Include near matches"),
     QT_TRANSLATE_NOOP("SettingsText", "Releases whose tracks are nearly as long as this disc's.")},
    {"metadata.ctdb/discogs", QT_TRANSLATE_NOOP("SettingsText", "Discogs's releases"), nullptr},
    {"metadata.ctdb/freedb", QT_TRANSLATE_NOOP("SettingsText", "freedb's releases"), nullptr},
    {"metadata.ctdb/musicbrainz", QT_TRANSLATE_NOOP("SettingsText", "MusicBrainz's releases"),
     QT_TRANSLATE_NOOP("SettingsText", "Only needed without MusicBrainz itself above.")},

    /* Verification */
    {"verify/methods", QT_TRANSLATE_NOOP("SettingsText", "Check tracks with"), nullptr},
    {"verify/repair", QT_TRANSLATE_NOOP("SettingsText", "Repair damaged tracks"),
     QT_TRANSLATE_NOOP("SettingsText", "With the CTDB's parity data, where it has some for the disc. Only "
                                       "whole discs in lossless formats.")},

    /* Window */
    {"gui/theme", QT_TRANSLATE_NOOP("SettingsText", "Colours"), nullptr},
    {"gui/language", QT_TRANSLATE_NOOP("SettingsText", "Language"), nullptr},

    /* Advanced */
    {"network/offline", QT_TRANSLATE_NOOP("SettingsText", "Work offline"),
     QT_TRANSLATE_NOOP("SettingsText", "Looks nothing up: no tags, cover or check against the databases.")},
    {"network/timeout", QT_TRANSLATE_NOOP("SettingsText", "Seconds to wait for a server"), nullptr},
    {"gui/notice-discs", QT_TRANSLATE_NOOP("SettingsText", "Notice discs with"),
     QT_TRANSLATE_NOOP("SettingsText", "How the window learns of a disc put in. With none ticked, press "
                                       "Refresh.")},
    {"accuraterip/server", QT_TRANSLATE_NOOP("SettingsText", "AccurateRip"), nullptr},
    {"ctdb/server", QT_TRANSLATE_NOOP("SettingsText", "CTDB, to check tracks"), nullptr},
    {"ctdb/parity-server", QT_TRANSLATE_NOOP("SettingsText", "CTDB, to repair them"),
     QT_TRANSLATE_NOOP("SettingsText", "Keep to https: over http, someone on the network could change what "
                                       "a repair writes.")},
    {"metadata.ctdb/server", QT_TRANSLATE_NOOP("SettingsText", "CTDB, for tags"), nullptr},
    {"metadata.musicbrainz/server", QT_TRANSLATE_NOOP("SettingsText", "MusicBrainz"), nullptr},
    {"metadata.musicbrainz/interval", QT_TRANSLATE_NOOP("SettingsText", "Between MusicBrainz requests (ms)"),
     QT_TRANSLATE_NOOP("SettingsText", "Its own server allows one a second.")},
    {"cover/server", QT_TRANSLATE_NOOP("SettingsText", "Cover Art Archive"), nullptr},

    /* Each format's */
    {"format.flac/compression-level", QT_TRANSLATE_NOOP("SettingsText", "Compression"),
     QT_TRANSLATE_NOOP("SettingsText", "0 is the fastest, 8 makes the smallest files. The audio is the "
                                       "same.")},
    {"format.flac/verify", QT_TRANSLATE_NOOP("SettingsText", "Check each file as it is written"), nullptr},
    {"format.flac/padding", QT_TRANSLATE_NOOP("SettingsText", "Room for tags (bytes)"),
     QT_TRANSLATE_NOOP("SettingsText", "Left free so that tags can be added later without writing the file "
                                       "again.")},
    {"format.opus/bitrate", QT_TRANSLATE_NOOP("SettingsText", "Bitrate (kbit/s)"), nullptr},
    {"format.opus/complexity", QT_TRANSLATE_NOOP("SettingsText", "Effort"),
     QT_TRANSLATE_NOOP("SettingsText", "0 is the fastest, 10 sounds the best.")},
    {"format.opus/vbr", QT_TRANSLATE_NOOP("SettingsText", "Variable bitrate"),
     QT_TRANSLATE_NOOP("SettingsText", "More bits where the music needs them.")},
    {"format.opus/padding", QT_TRANSLATE_NOOP("SettingsText", "Room for tags (bytes)"),
     QT_TRANSLATE_NOOP("SettingsText", "Left free so that tags can be added later without writing the file "
                                       "again.")},
    {"format.mp3/mode", QT_TRANSLATE_NOOP("SettingsText", "Bitrate"), nullptr},
    {"format.mp3/vbr-quality", QT_TRANSLATE_NOOP("SettingsText", "Quality, when variable"),
     QT_TRANSLATE_NOOP("SettingsText", "0 sounds the best, 9 makes the smallest files.")},
    {"format.mp3/bitrate", QT_TRANSLATE_NOOP("SettingsText", "kbit/s, when constant"), nullptr},
    {"format.mp3/padding", QT_TRANSLATE_NOOP("SettingsText", "Room for tags (bytes)"),
     QT_TRANSLATE_NOOP("SettingsText", "Left free so that tags can be added later without writing the file "
                                       "again.")},
    {"format.wavpack/level", QT_TRANSLATE_NOOP("SettingsText", "Compression"),
     QT_TRANSLATE_NOOP("SettingsText", "A higher one makes smaller files, slower to write and play. The "
                                       "audio is the same.")},
    {"format.wavpack/extra", QT_TRANSLATE_NOOP("SettingsText", "Extra effort"),
     QT_TRANSLATE_NOOP("SettingsText", "Slightly smaller files, slower to write.")},
    {"format.wavpack/md5", QT_TRANSLATE_NOOP("SettingsText", "Store the audio's MD5"),
     QT_TRANSLATE_NOOP("SettingsText", "To check the file by later.")},
    {"format.wav/tags", QT_TRANSLATE_NOOP("SettingsText", "Write tags"),
     QT_TRANSLATE_NOOP("SettingsText", "Few players read them in WAV files.")},
};

const Choice choices[] = {
    {"output/data-tracks", "none", QT_TRANSLATE_NOOP("SettingsText", "Not kept")},
    {"output/data-tracks", "raw", QT_TRANSLATE_NOOP("SettingsText", "Every sector, as a .bin file")},
    {"output/data-tracks", "iso", QT_TRANSLATE_NOOP("SettingsText", "An .iso image")},
    {"output/data-tracks", "directory", QT_TRANSLATE_NOOP("SettingsText", "Its files, in a folder")},
    {"output/deemphasis", "auto", QT_TRANSLATE_NOOP("SettingsText", "Take it out where the disc says so")},
    {"output/deemphasis", "never", QT_TRANSLATE_NOOP("SettingsText", "Leave the audio as read")},
    {"output/deemphasis", "force", QT_TRANSLATE_NOOP("SettingsText", "Take it out of every track")},
    {"cover/size", "250", QT_TRANSLATE_NOOP("SettingsText", "Up to 250 pixels")},
    {"cover/size", "500", QT_TRANSLATE_NOOP("SettingsText", "Up to 500 pixels")},
    {"cover/size", "1200", QT_TRANSLATE_NOOP("SettingsText", "Up to 1200 pixels")},
    {"cover/size", "original", QT_TRANSLATE_NOOP("SettingsText", "As large as it is there")},
    {"replaygain/peak", "true", QT_TRANSLATE_NOOP("SettingsText", "True peak")},
    {"replaygain/peak", "sample", QT_TRANSLATE_NOOP("SettingsText", "Sample peak")},
    {"drive/offset", "auto", QT_TRANSLATE_NOOP("SettingsText", "Automatic")},
    {"drive/speed", "auto", QT_TRANSLATE_NOOP("SettingsText", "As the drive is set")},
    {"drive/speed", "max", QT_TRANSLATE_NOOP("SettingsText", "The fastest")},
    {"drive/paranoia-speed", "same", QT_TRANSLATE_NOOP("SettingsText", "The reading speed")},
    {"drive/paranoia-speed", "max", QT_TRANSLATE_NOOP("SettingsText", "The fastest")},
    {"drive/secure-read", "paranoia", QT_TRANSLATE_NOOP("SettingsText", "With paranoia")},
    {"drive/secure-read", "re-read", QT_TRANSLATE_NOOP("SettingsText", "Read again and compare")},
    {"drive/passes", "auto", QT_TRANSLATE_NOOP("SettingsText", "Automatic")},
    {"drive/paranoia", "off", QT_TRANSLATE_NOOP("SettingsText", "Off")},
    {"drive/paranoia", "overlap", QT_TRANSLATE_NOOP("SettingsText", "Overlapping reads only")},
    {"drive/paranoia", "full", QT_TRANSLATE_NOOP("SettingsText", "Full")},
    {"gui/theme", "auto", QT_TRANSLATE_NOOP("SettingsText", "The system's")},
    {"gui/theme", "light", QT_TRANSLATE_NOOP("SettingsText", "Light")},
    {"gui/theme", "dark", QT_TRANSLATE_NOOP("SettingsText", "Dark")},
    {"format.mp3/mode", "vbr", QT_TRANSLATE_NOOP("SettingsText", "Variable")},
    {"format.mp3/mode", "cbr", QT_TRANSLATE_NOOP("SettingsText", "Constant")},
};

QString shown(const char *text)
{
    return text ? QCoreApplication::translate("SettingsText", text)
                : QString();
}

const Text *find(const QString &id)
{
    for (const Text &t : texts)
        if (id == QLatin1String(t.id))
            return &t;
    return nullptr;
}

} // namespace

QString settingLabel(const QString &id)
{
    const Text *t = find(id);
    return t ? shown(t->label) : QString();
}

QString settingHelp(const QString &id)
{
    const Text *t = find(id);
    return t ? shown(t->help) : QString();
}

QString settingChoice(const QString &id, const QString &value)
{
    for (const Choice &c : choices)
        if (id == QLatin1String(c.id) && value == QLatin1String(c.value))
            return shown(c.text);
    return QString();
}
