/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MADRIP_GUI_MAINWINDOW_H
#define MADRIP_GUI_MAINWINDOW_H

#include <QElapsedTimer>
#include <QMainWindow>
#include <QPointer>

#include <functional>
#include <QThread>
#include <QVector>

#include <madrip/watch.h>

#include "ripworker.h"

class QAction;
class QCloseEvent;
class QDragEnterEvent;
class QDropEvent;
class QSplitter;
class QToolButton;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QTableWidget;

class CheckDialog;
class Player;

class MainWindow : public QMainWindow {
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
    /* The .desktop file's name, the app ID: io.github.nicosp.madrip. */
    static QString desktopFileName();
    /* Whether a window reads the disc by itself, when it opens and when
     * another drive is chosen (the default); the tests say not. */
    static void setReadsByItself(bool reads);

  protected:
    /* The track list's placeholder, kept the size of the list. */
    bool eventFilter(QObject *watched, QEvent *event) override;

  public:
    /* A message for the log, from any thread. */
    void post(int level, const QString &text);

    /* Check the finished rip of @cue (madrip verify), or repair it into
     * @dir (madrip repair): what the Verify and Repair actions do once
     * they have asked which. */
    void verifyRip(const QString &cue);
    /* A file dropped on the window: a disc image, opened; a rip's cue
     * sheet, asked whether to verify it or open it as a disc. */
    void openDropped(const QString &path);
    void repairRip(const QString &cue, const QString &dir);

    /* A disc put in @device (@arrived), or taken out: read if it is the
     * drive chosen and the window is idle, or the list cleared.  What
     * the watch (gui/notice-discs) calls, on the window's thread. */
    void discChanged(bool arrived, const QString &device);
    /* A drive plugged in (@added) or unplugged: the drive list again,
     * now or once the window is idle. */
    void driveChanged(bool added, const QString &device);

    /* Bulk Rip: each disc read from now on ripped, every audio track of
     * it, the release asked where several match (or one not by disc
     * ID), and its tray opened after if @eject; the disc read now too,
     * if @now.  What the Bulk Rip dialog starts; endBulk() ends it, as
     * does Stop. */
    void startBulk(bool eject, bool now);
    void endBulk();
    bool bulk() const
    {
        return bulk_;
    }

  signals:
    void requestRead(const QString &device);
    void requestChoose(int index);
    void requestRip(const QVector<int> &tracks, const TagEdits &edits);
    void requestRipOverwriting(const QVector<int> &tracks,
                               const TagEdits &edits);
    void requestRipResuming(const QVector<int> &tracks,
                            const TagEdits &edits);
    void requestRipTest(const QVector<int> &tracks, const TagEdits &edits);
    void requestReconfigure();
    /* The worker's settings: the window's, made again. */
    void settingsChanged(const SharedSettings &settings);
    void requestEject(const QString &device);
    void requestSearch(const QString &artist, const QString &title);
    void requestVerify(const QString &cue);
    void requestRepair(const QString &cue, const QString &dir);

  private slots:
    void refreshDrives();
    void openImage();
    void openPath(const QString &path);
    void readDisc();
    void rip();
    /* Read and check the tracks ticked, writing nothing. */
    void test();
    void stop();
    /* Esc: Stop, asked first when it would end a rip. */
    void askStop();
    void editSettings();
    void showAbout();
    void eject();
    void onEjected();
    void onCover(const QByteArray &image);
    /* Search MusicBrainz: askSearch() asks what for, startSearch() does. */
    void askSearch();
    void startSearch(const QString &artist, const QString &title);
    void onSearched(const DiscInfo &releases, int found,
                    const QString &error);
    void releaseChosen(int item);
    void chooseRelease(int item);

    void onDiscRead(const DiscInfo &disc);
    void onProgress(int track, qint64 done, qint64 total);
    void onStatus(const madrip_rip_status &status);
    void onMessage(int level, const QString &text);
    void onTrackDone(const TrackResult &track);
    void onRipped(const QString &summary, bool exact);
    void onFailed(const QString &error, bool cancelled);
    /* The rip refused, its files there already: write over them, if
     * asked to (not in Bulk Rip, which goes on to the next disc). */
    void onExists(const QString &error);
    /* A rip found @drive's read offset from the disc: saved as its own. */
    void onOffsetFound(const madrip_drive_info &drive, int offset);
    /* [output] after's command, run as the rip finished: its output to
     * the log as it comes, then how it ended. */
    void onRunAfter(const QString &command, const QStringList &environment);
    void onChecked(const QString &summary, bool ok);
    /* Ask which rip (and, to repair, where to), then do it. */
    void askVerify();
    void askRepair();
    /* Bulk Rip…: its dialog, or its end if it is on. */
    void askBulk();

  protected:
    void closeEvent(QCloseEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    void changeEvent(QEvent *event) override;

  private:
    /* Where the window was, and the drive: window.ini, beside the
     * settings read (madrip.conf's place), or none with --no-config. */
    QString windowStatePath() const;
    void restoreWindowState();
    void setColumnModes();
    void sizeColumns();
    void saveWindowState();
    void clearDisc();
    void fillReleases();
    void loadSettings();
    void readSettings();
    void setBusy(bool busy);
    void showTracks();
    /* Play the track in @row, or stop it if it is playing. */
    void togglePlay(int row);
    int driveMaxRead(const QString &device) const;
    /* The drives' list: each drive's own settings' section. */
    static constexpr int SectionRole = Qt::UserRole + 1;
    /* The play buttons as the player is: ■ on the one playing. */
    void showPlaying();
    /* Tick the tracks that @tick says to, of those the user may tick. */
    void setTicks(const std::function<bool(int row)> &tick);
    /* The tick column's header as the ticks are: all, none, some. */
    void showTickHeader();
    /* What the empty track list says, as the disc is. */
    void showPlaceholder(const QString &text);
    /* Where rips go, as the settings say now, in the status bar. */
    void showDestination();
    int rowOf(int track) const;
    /* Rip the tracks ticked; false, with why in the status bar, if not. */
    bool startRip(bool test = false);
    /* Bulk Rip: the disc read, ripped; and done with, its tray opened. */
    void bulkRip();
    void bulkFinished();
    /* Which release tags the disc, for Bulk Rip: the item of release_,
     * or -1 to leave the disc be. */
    int askRelease();
    /* The Choose… button: any release of those found, or none. */
    void pickRelease();
    /* How many releases there are to choose from, if more than one. */
    void showReleaseNote();
    void showBulk();
    void ejectDevice(const QString &device);
    NamingExample namingExample() const;
    TagEdits edits() const;
    /* What was typed over the release chosen, kept for when it is chosen
     * again; and put back, by showTracks(). */
    void keepEdits();
    void putBack(const TagEdits &edits);
    /* What came of a rip, Verify or Repair, under the track list until the
     * next: @bad in red, with a link to @folder if there is one. */
    void showResult(const QString &text, bool bad,
                    const QString &folder = QString());
    void hideResult();
    /* The log, shown or folded; what its button says, folded. */
    void showDetails(bool shown);
    void showDetailsText();
    /* The rip done, or an answer wanted: said to whoever is in another
     * window, by the title (@how) and the desktop. */
    void callAttention(const QString &how);
    void showTitle();
    /* The settings file: where it was read from, and where the window
     * saves it (the user's, for the system's); false, said, if there is
     * none to save. */
    bool settingsPaths(QString *read, QString *write);
    /* Where rips go: asked, and kept in the settings, if they say
     * nowhere; false if none was chosen. */
    bool askRipDirectory();
    /* The tags dialog, at the album's (-1) or a row's track. */
    void editTags(int row);
    /* Why a value of the album's is not one MusicBrainz takes; marks it. */
    QString checkAlbum();

    QString configPath_;
    bool noConfig_;
    madrip_ctx *ctx_ = nullptr;
    SharedSettings settings_; /* readSettings()'s, or saved since */
    /* Discs put in and taken out, as gui/notice-discs says; none in
     * the tests, which read no drive. */
    madrip_watch *watch_ = nullptr;
    bool drivesChanged_ = false; /* while busy: refreshDrives() after */
    /* While busy, the last disc put in or taken out: discChanged() after. */
    struct PendingDisc {
        bool set = false;
        bool arrived = false;
        QString device;
    } pendingDisc_;
    void startWatch();
    QThread thread_;
    RipWorker *worker_ = nullptr;

    QComboBox *drives_;
    QComboBox *release_;
    /* The album's tags, editable; each keeps the release's as "original". */
    QLineEdit *albumArtist_, *albumTitle_, *date_, *genre_;
    QTableWidget *table_;
    QProgressBar *progress_;
    /* Under it while a rip runs: the track, what it does and how fast;
     * the rip's time; what the track's reads met. */
    QWidget *ripInfo_ = nullptr;
    QLabel *ripNow_ = nullptr, *ripTime_ = nullptr, *ripReads_ = nullptr;
    QPlainTextEdit *log_;
    QAction *openAct_, *readAct_, *ripAct_, *stopAct_,
        *ejectAct_, *verifyAct_, *repairAct_, *settingsAct_, *aboutAct_,
        *quitAct_, *escAct_, *bulkAct_, *testAct_, *tagsAct_;
    QSplitter *split_ = nullptr;
    QLabel *cover_ = nullptr;      /* the release's front cover, small */
    QToolButton *search_ = nullptr, *pick_ = nullptr;
    QLabel *releaseNote_ = nullptr;
    /* Edited in the tags dialog, over the release's: the tags the album's
     * fields and the track list do not show (which keep their own). */
    TagEdits moreEdits_;
    /* Where rips go, chosen with --no-config: for this session alone. */
    QString sessionRipDirectory_;
    QToolButton *addToMusicBrainz_ = nullptr;
    Player *player_ = nullptr;     /* a track played before ripping */
    QLabel *placeholder_ = nullptr; /* over the track list while empty */
    QLabel *destination_ = nullptr; /* where rips go, in the status bar */
    static bool readsByItself_;
    /* The drive or image the user chose, now or the last time: empty, the
     * default drive; null, never chosen.  It stays when the drive is
     * unplugged and the list shows another meanwhile. */
    QString chosenDrive_;
    bool fillingDrives_ = false; /* the list changes, not the choice */
    void showDefaultDrive();
    void chooseDrive(); /* the entry shown, by the user */

    DiscInfo disc_;
    bool busy_ = false;
    /* What makes the window busy that closing it, or Esc, would end. */
    enum class Work { None,
                      Rip,
                      Files } work_ = Work::None;
    QString titleNote_;            /* before "madrip" in the title */
    QString ripFolder_;            /* where the rip's first file went */
    QString ripCue_;               /* its cue sheet, to verify */
    QLabel *result_ = nullptr;     /* showResult()'s */
    /* Verify's or Repair's window: the running one's, or the last. */
    QPointer<CheckDialog> check_;
    QString repairedInto_; /* Repair's directory; empty for Verify */
    void openCheck(const QString &title, const QString &cue);
    QToolButton *details_ = nullptr;
    int unseen_ = 0;               /* warnings logged while it is folded */
    int driveCount_ = 0;
    QLabel *problem_ = nullptr;    /* what is wrong with a date or genre */
    /* What was typed over each release, by its index (-1: none). */
    QMap<int, TagEdits> releaseEdits_;
    bool testing_ = false;         /* the rip running is a test */
    bool canRip_ = false;          /* a session is open, not yet run */
    QVector<int> ripTracks_;       /* the tracks being ripped, in order */
    int statusTrack_ = -1;         /* the track onStatus() told of last */
    QString lastRipDir_;           /* where Verify and Repair looked last */
    bool bulk_ = false;            /* Bulk Rip on */
    bool columnsSized_ = false;    /* the track list's, by sizeColumns()
                                      or the saved window state */
    bool bulkEject_ = true;        /* its tray opened after each disc */
    bool bulkRipping_ = false;     /* a disc of Bulk Rip's being ripped */
    bool reading_ = false;         /* a disc being read (readDisc()) */
    QString readDevice_;           /* the drive read, as chosen then */
    int bulkDone_ = 0, bulkFailed_ = 0;
    QLabel *bulkLabel_ = nullptr;  /* "Bulk Rip: 2 discs", in the status bar */
};

#endif
