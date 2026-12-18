/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MADRIP_GUI_PLAYER_H
#define MADRIP_GUI_PLAYER_H

#include <QObject>
#include <QString>

#include <memory>

#include <madrip/core.h>

/*
 * Plays a track from a drive or a disc image, to listen to before
 * ripping: read as it plays (no paranoia, no offset, a drive handle of
 * its own) on a thread of its own, into a few seconds' buffer that the
 * sound card takes from (Qt Multimedia's QAudioSink).  One track at a
 * time.  It holds the drive only while it plays: stopAndWait() before
 * anything else reads it or opens its tray.
 *
 * Without Qt Multimedia (MADRIP_GUI_PLAYBACK undefined), available() is
 * false and play() fails.
 */
class Player : public QObject {
    Q_OBJECT

  public:
    explicit Player(madrip_ctx *ctx, QObject *parent = nullptr);
    ~Player() override;

    /* Whether madrip was built with playback. */
    static bool available();
    /* The track playing, or -1. */
    int track() const
    {
        return track_;
    }

  public slots:
    /* Play @sectors sectors from @start of @device (a drive or an
     * image) as track @track: started, then position as it plays, then
     * stopped (or failed).  @maxRead: the most sectors a read of the
     * drive asks for, its own setting; 0 for madrip's own. */
    void play(const QString &device, int track, int start, int sectors,
              int maxRead = 0);
    /* Stop playing: stopped.  The reading ends soon after. */
    void stop();
    /* Stop, and wait for the reading to end, so the drive is free. */
    void stopAndWait();

  signals:
    void started(int track);
    /* Seconds played of track @track. */
    void position(int track, int seconds);
    void stopped(int track);
    void failed(int track, const QString &error);

  private:
    struct State;
    void finish(bool emitStopped);
    /* Whether play @id is the one playing. */
    bool current(quint64 id) const;
    /* Start the sound card on play @id's buffer, once it has enough. */
    void startOutput(quint64 id);

    madrip_ctx *ctx_;
    int track_ = -1;
    quint64 plays_ = 0;
    std::unique_ptr<State> s_;
};

#endif
