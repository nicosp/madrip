/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MADRIP_GUI_RIPWORKER_H
#define MADRIP_GUI_RIPWORKER_H

#include <QMap>
#include <QHash>
#include <QObject>
#include <QPair>
#include <QString>
#include <QVector>

#include <atomic>
#include <memory>

#include <madrip/core.h>
#include <madrip/metadata.h>
#include <madrip/rip.h>
#include <madrip-app/settings.h>
#include <madrip/repair.h>

/* What the window shows of a disc, a release and a track ripped: plain
 * Qt values, so that they cross from the worker's thread to the
 * window's. */

struct TrackInfo {
    int number = 0;
    int sectors = 0;
    bool audio = true;
    /* Number 0: what is before track 1's INDEX 01, ripped with track 1 as
     * track 0 if it is audio, the cue sheet's PREGAP if silence. */
    bool hidden = false;
    /* Where it starts: the sector (LSN) to play it from. */
    int start = 0;
};

struct ReleaseInfo {
    QString description, provider;
    bool exact = false;
    QString album, artist, date, genre;
    bool searched = false; /* found by a search, not the lookup */
    QMap<int, QPair<QString, QString>> tracks; /* title, artist */
    /* Every tag, in order, a key once for each of its values: the
     * album's, and each track's (by number). */
    QList<QPair<QString, QString>> albumTags;
    QMap<int, QList<QPair<QString, QString>>> trackTags;
};

struct DiscInfo {
    QString device, drive;
    QVector<TrackInfo> tracks;
    QVector<ReleaseInfo> releases;
    int chosen = -1;
    /* MusicBrainz's page adding the disc, if it does not know its ID. */
    QString musicbrainzUrl;
    /* What the disc itself says that names may use: its MusicBrainz disc
     * ID, and its barcode if it has one. */
    QList<QPair<QString, QString>> tags;
};

struct TrackResult {
    int number = 0;
    /* Verified, or exact with no database to say otherwise: shown as
     * usual; else (inexact, or contradicted) in red. */
    bool good = true;
    QString status; /* "Accurate (38 + 29 of 69)", say */
    QStringList paths;
};

/* Tags edited by hand: KEY to its values, {""} to take it out; for the
 * album, and by track number. */
struct TagEdits {
    QMap<QString, QStringList> album;
    QMap<int, QMap<QString, QStringList>> tracks;
};

/* A track for the settings to name, as an example: its tags, and what was
 * typed over them. */
struct NamingExample {
    QList<QPair<QString, QString>> tags;
    QMap<QString, QStringList> edits;
};

Q_DECLARE_METATYPE(DiscInfo)
Q_DECLARE_METATYPE(TrackResult)
Q_DECLARE_METATYPE(TagEdits)
Q_DECLARE_METATYPE(madrip_drive_info)
Q_DECLARE_METATYPE(madrip_rip_status)

/* Settings the window and its worker share: they never change, so either
 * thread reads them, and the last to let go of them frees them. */
using SharedSettings = std::shared_ptr<madrip_settings>;
inline SharedSettings shareSettings(madrip_settings *settings)
{
    return SharedSettings(settings, madrip_settings_free);
}
Q_DECLARE_METATYPE(SharedSettings)

/*
 * A rip session (madrip/rip.h) on a thread of its own: the window asks
 * through queued slots and hears through signals.  It lives in that
 * thread; only cancel() and uncancel() are called from the window's, and are
 * atomic.
 */
class RipWorker : public QObject {
    Q_OBJECT

  public:
    /* Where rips go: the settings' output.directory, made absolute; empty
     * if they set none (it has no default: the window asks). */
    static QString ripDirectory(const madrip_settings *settings);
    static QString sessionDirectory(const madrip_settings *settings);

    explicit RipWorker(madrip_ctx *ctx);
    ~RipWorker() override;

    /* Stop what runs, at its next check. */
    void cancel()
    {
        stop_ = true;
    }
    /* What was stopped is done with: called before asking for more, not
     * as that begins, or a Stop between the two would be lost. */
    void uncancel()
    {
        stop_ = false;
    }

  public slots:
    /* The settings to read from now on: the window's, made again. */
    void setSettings(const SharedSettings &settings);
    /* A new session on @device (empty: the default drive), its TOC and
     * the releases found: discRead, or failed. */
    void readDisc(const QString &device);
    /* The release to tag with: an index of DiscInfo::releases, or -1. */
    void choose(int index);
    /* Rip the tracks numbered, with @edits over the release's tags:
     * trackDone for each, then ripped or failed.  The session stays, to
     * rip again. */
    void rip(const QVector<int> &tracks, const TagEdits &edits);
    /* rip(), writing over the files there already, after exists. */
    void ripOverwriting(const QVector<int> &tracks, const TagEdits &edits);
    /* rip(), keeping the tracks whose files are there already and as the
     * databases' rips (madrip_rip_options.resume), after exists. */
    void ripResuming(const QVector<int> &tracks, const TagEdits &edits);
    /* rip(), writing nothing: the tracks read and checked as a rip would
     * (madrip_rip_options.test). */
    void ripTest(const QVector<int> &tracks, const TagEdits &edits);
    /* The settings changed (and were read again): the session takes them,
     * keeping the disc, its releases and the tags edited; reconfigured,
     * or, where they will not do, the session let go and why. */
    void reconfigure();
    /* Search MusicBrainz by artist and title (either empty): searched,
     * with every release (those found last), how many were found, or -1
     * and why not. */
    void search(const QString &artist, const QString &title);
    /* Let the session go, then open @device's tray: ejected or failed. */
    void eject(const QString &device);
    /* A finished rip, from its cue sheet's files (madrip verify): the
     * report a line at a time as messages, then checked or failed. */
    void verifyRip(const QString &cue);
    /* The rip of @cue repaired from the CTDB's parity data into @dir
     * (madrip repair): the same. */
    void repairRip(const QString &cue, const QString &dir);

  signals:
    /* reconfigure()'s answer: @kept, or the session let go and @error. */
    void reconfigured(bool kept, const QString &error);
    /* What the reading of a disc is doing, for the window to say. */
    void stage(const QString &text);
    void ejected();
    void searched(const DiscInfo &releases, int found, const QString &error);
    /* The chosen release's front cover, small, for the window; empty
     * for none (no release, none at the Cover Art Archive, cover art
     * off). */
    void cover(const QByteArray &image);
    void discRead(const DiscInfo &disc);
    void progress(int track, qint64 done, qint64 total);
    /* How the rip is going (madrip_rip_callbacks.status), a few times a
     * second. */
    void status(const madrip_rip_status &status);
    void message(int level, const QString &text);
    void trackDone(const TrackResult &track);
    void ripped(const QString &summary, bool exact);
    /* Before ripped: the cue sheet of the rip, which verifyRip() can check
     * (of a lossless format). */
    void cueWritten(const QString &cue);
    /* verifyRip's or repairRip's verdict: @ok, all is well. */
    void checked(const QString &summary, bool ok);
    /* The session is gone, but for readDisc() and eject(), which say so
     * themselves: nothing to rip until the disc is read again. */
    void sessionLost();
    void failed(const QString &error, bool cancelled);
    /* rip() refused, its files there already (@error says which): the
     * session kept, for ripOverwriting(), or let go by readDisc() or
     * eject(). */
    void exists(const QString &error);
    /* The rip found the drive's read offset from the disc (it is not in
     * AccurateRip's list): @drive's to keep, as its [drive.MODEL] offset.
     * Before ripped or failed. */
    void offsetFound(const madrip_drive_info &drive, int offset);
    /* A rip done, and [output] after set: @command to run, with
     * @environment ("NAME=VALUE", madrip_app_after_environment()'s). */
    void runAfter(const QString &command, const QStringList &environment);

  private:
    static void onProgress(void *opaque, int track, int64_t done,
                           int64_t total);
    static void onStatus(void *opaque, const madrip_rip_status *status);
    static bool onCancelled(void *opaque);
    static void onMessage(void *opaque, const madrip_rip_message *m);
    static void onTrackDone(void *opaque, const madrip_rip_track *track);
    static void onFilesProgress(void *opaque, int64_t done, int64_t total);
    /* The settings' verify methods and servers, or false and failed. */
    bool checkOptions(madrip_rip_options *o);

    void closeSession();
    bool sameDisc(QString *why);
    void ripOnce(const QVector<int> &tracks, const TagEdits &edits,
                 bool madrip_rip_options::*flag);

    madrip_ctx *ctx_;
    SharedSettings settings_;
    madrip_rip *rip_ = nullptr;
    SharedSettings optionsSettings_; /* those options_ points into */
    madrip_rip_options options_; /* points into them and device_ */
    QByteArray device_;
    QByteArray directory_; /* ripDirectory()'s, while the options use it */
    std::atomic<bool> stop_{false};
    bool ran_ = false; /* the session ripped, or tried to */
    /* Covers fetched for this session's releases. */
    QHash<const madrip_release *, QByteArray> covers_;
    size_t lookedUp_ = 0; /* releases the lookup found; a search's after */
    void describeReleases(DiscInfo &disc) const;
    void fetchCover();
};

#endif
