/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MADRIP_GUI_MAINWINDOW_H
#define MADRIP_GUI_MAINWINDOW_H

#include <QMainWindow>
#include <QThread>
#include <QVector>

#include "ripworker.h"

class QAction;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QTableWidget;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    /* @configPath: the configuration file to use in place of the one
     * found (next to madrip, the user's, the system's); @noConfig: none. */
    explicit MainWindow(const QString &configPath = QString(),
                        bool noConfig = false);
    ~MainWindow() override;

    /* What the application needs before a window: its icon, and the
     * desktop entry's name, by which Wayland finds the icon. */
    static void setUpApplication();

    /* A message for the log, from any thread. */
    void post(int level, const QString &text);

signals:
    void requestRead(const QString &device);
    void requestChoose(int index);
    void requestRip(const QVector<int> &tracks, const TagEdits &edits);
    void requestForget();

private slots:
    void refreshDrives();
    void openImage();
    void readDisc();
    void rip();
    void stop();
    void editSettings();
    void showAbout();
    void releaseChosen(int item);

    void onDiscRead(const DiscInfo &disc);
    void onProgress(int track, int done, int total);
    void onMessage(int level, const QString &text);
    void onTrackDone(const TrackResult &track);
    void onRipped(const QString &summary, bool exact);
    void onFailed(const QString &error, bool cancelled);

private:
    void loadSettings();
    void readSettings();
    void setBusy(bool busy);
    void showTracks();
    int rowOf(int track) const;
    TagEdits edits() const;
    /* Why a value of the album's is not one MusicBrainz takes; marks it. */
    QString checkAlbum();

    QString configPath_;
    bool noConfig_;
    madrip_ctx *ctx_ = nullptr;
    madrip_settings *settings_ = nullptr;
    QThread thread_;
    RipWorker *worker_ = nullptr;

    QComboBox *drives_;
    QComboBox *release_;
    /* The album's tags, editable; each keeps the release's as "original". */
    QLineEdit *albumArtist_, *albumTitle_, *date_, *genre_;
    QTableWidget *table_;
    QProgressBar *progress_;
    QPlainTextEdit *log_;
    QAction *refreshAct_, *openAct_, *readAct_, *ripAct_, *stopAct_,
        *settingsAct_, *aboutAct_;

    DiscInfo disc_;
    bool busy_ = false;
    bool canRip_ = false;          /* a session is open, not yet run */
    qint64 ripSectors_ = 0;        /* of the tracks being ripped */
    qint64 doneSectors_ = 0;       /* of the tracks done */
};

#endif
