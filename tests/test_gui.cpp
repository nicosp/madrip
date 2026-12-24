/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * madrip-gui's window against the test image, on Qt's offscreen
 * platform: read the disc, choose a release, rip some tracks; and the
 * settings dialog keeping a file as it was.  test_gui DISC.cue
 */

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QVector>
#include <QLabel>
#include <QGroupBox>
#include <QFileDialog>
#include <QHeaderView>
#include <QKeySequence>
#include <QFileInfo>
#include <QLineEdit>
#include <QListWidget>
#include <QTreeWidget>
#include <QMessageBox>
#include <QTableWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScopeGuard>
#include <QScrollArea>
#include <QSpinBox>
#include <QTabWidget>
#include <QStatusBar>
#include <QTableWidget>
#include <QToolButton>
#include <QSignalSpy>
#include <QTimer>
#include <QApplication>
#include <QStandardPaths>
#include <QPainter>
#include <QStyleOption>
#include <QTest>

#include <functional>
#include <memory>

#include "aboutdialog.h"
#include "icons.h"
#include "mainwindow.h"
#include "player.h"
#include "releasedialog.h"
#include "ripworker.h"
#include "translations.h"
#include "commandstab.h"
#include "settingsdialog.h"
#include "settingstext.h"
#include "tagdialog.h"
#include "theme.h"

static QString image;

/* Answer the modal dialog named @name, when it opens, with @answer. */
static void whenAsked(const QString &name,
                      const std::function<void(QDialog *)> &answer,
                      int tries = 400)
{
    QTimer::singleShot(25, qApp, [name, answer, tries] {
        auto *d = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (d && d->objectName() == name)
            answer(d);
        else if (tries > 0)
            whenAsked(name, answer, tries - 1);
    });
}

/* The settings' page @title shown: the list of pages, or null. */
static QListWidget *showSettingsPage(const SettingsDialog &d, const char *title)
{
    auto *pages = d.findChild<QListWidget *>(QStringLiteral("pageList"));
    auto found =
        pages ? pages->findItems(QString::fromLatin1(title), Qt::MatchExactly)
              : QList<QListWidgetItem *>();
    if (found.isEmpty())
        return nullptr;
    pages->setCurrentItem(found.first());
    return pages;
}

class TestGui : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase();
    void readAndRip();
    void keepWhatWasTyped();
    void stopAndClose();
    void verifyLinkAndDrop();
    void details();
    void driveChoice();
    void testDisc();
    void settingsKeepTheFile();
    void settingsInWords();
    void namesShown();
    void darkBoxes();
    void themes();
    void readmeScreenshot();
    void icons();
    void about();
    void hiddenTrack();
    void editMetadata();
    void tagDialog();
    void askRipDirectory();
    void dataTrack();
    void windowState();
    void coverPreview();
    void searchRelease();
    void chooseRelease();
    void language();
    void verifyAndRepair();
    void discNotices();
    void bulkRip();
    void bulkSkipAndUnreadable();
    void replaceFiles();
    void replaceAfterBulk();
    void driveOffsetSetting();
    void commandsTab();
};

static void writeFile(const QString &path, const QByteArray &text)
{
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write(text);
}

static QByteArray readFile(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

void TestGui::initTestCase()
{
    QDir(QStringLiteral("gui-work")).removeRecursively();
    QVERIFY(QDir().mkpath(QStringLiteral("gui-work")));
}

void TestGui::readAndRip()
{
    QString conf = QStringLiteral("gui-work/madrip.conf");
    writeFile(conf, "[output]\n"
                    "format = pcm\n"
                    "directory = gui-work/rips\n"
                    "naming = %tracknumber%\n"
                    "[metadata]\n"
                    "providers = cdtext\n"
                    "[verify]\n"
                    "methods = none\n");
    MainWindow w(conf);
    w.show();
    auto *drives = w.findChild<QComboBox *>(QStringLiteral("drives"));
    auto *release = w.findChild<QComboBox *>(QStringLiteral("release"));
    auto *table = w.findChild<QTableWidget *>(QStringLiteral("tracks"));
    auto *read = w.findChild<QAction *>(QStringLiteral("read"));
    auto *rip = w.findChild<QAction *>(QStringLiteral("rip"));
    QVERIFY(drives && release && table && read && rip);
    /* Where rips go, as the settings say, in the status bar. */
    {
        auto *where = w.findChild<QLabel *>(QStringLiteral("destination"));
        QVERIFY(where);
        QVERIFY2(where->text().contains(QStringLiteral("rips")),
                 qPrintable(where->text()));
        QVERIFY(where->toolTip().contains(QDir::toNativeSeparators(
            QDir(QStringLiteral("gui-work/rips")).absolutePath())));
    }
    QVERIFY(!rip->isEnabled());

    drives->addItem(QStringLiteral("disc.cue"), image);
    drives->setCurrentIndex(drives->count() - 1);
    read->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(rip->isEnabled(), 20000);

    /* The TOC, and CD-Text's release, chosen by disc ID. */
    QCOMPARE(table->rowCount(), 3);
    QCOMPARE(release->count(), 2);
    QCOMPARE(release->currentIndex(), 1);
    QCOMPARE(table->item(0, 3)->text(), QStringLiteral("First"));
    QCOMPARE(table->item(0, 4)->text(), QStringLiteral("A. Singer"));
    /* Each audio track can be played; a second click stops it. */
    if (Player::available()) {
        auto *player = w.findChild<Player *>();
        auto *play = w.findChild<QToolButton *>(QStringLiteral("play1"));
        QVERIFY(player && play);
        QSignalSpy failed(player, &Player::failed);
        play->click();
        if (failed.isEmpty()) { /* no sound output here: it says so */
            QCOMPARE(player->track(), 1);
            QVERIFY(play->toolTip().startsWith(QStringLiteral("Stop")));
            play->click();
        }
        QCOMPARE(player->track(), -1);
        QVERIFY(play->toolTip().startsWith(QStringLiteral("Play track 1")));
    }
    QCOMPARE(table->item(1, 5)->text(), QStringLiteral("0:14"));
    /* None: the titles go. */
    release->setCurrentIndex(0);
    QCOMPARE(table->item(0, 3)->text(), QString());
    release->setCurrentIndex(1);
    QCOMPARE(table->item(0, 3)->text(), QStringLiteral("First"));

    /* The tick column's header: all ticked, a click unticks them all,
     * another ticks them all; one unticked, it says some. */
    {
        QHeaderView *header = table->horizontalHeader();
        auto ticked = [table] {
            int n = 0;
            for (int row = 0; row < table->rowCount(); row++)
                n += table->item(row, 0)->checkState() == Qt::Checked;
            return n;
        };
        QCOMPARE(ticked(), 3);
        QCOMPARE(table->horizontalHeaderItem(0)->text(),
                 QStringLiteral("\u2611"));
        emit header->sectionClicked(0);
        QCOMPARE(ticked(), 0);
        QCOMPARE(table->horizontalHeaderItem(0)->text(),
                 QStringLiteral("\u2610"));
        emit header->sectionClicked(0);
        QCOMPARE(ticked(), 3);
        table->item(1, 0)->setCheckState(Qt::Unchecked);
        QCOMPARE(table->horizontalHeaderItem(0)->text(),
                 QStringLiteral("\u229f"));
        emit header->sectionClicked(0); /* some: all */
        QCOMPARE(ticked(), 3);
    }

    /* Tracks 1 and 2. */
    table->item(2, 0)->setCheckState(Qt::Unchecked);
    auto *ripInfo = w.findChild<QWidget *>(QStringLiteral("ripInfo"));
    auto *ripNow = w.findChild<QLabel *>(QStringLiteral("ripNow"));
    auto *ripTime = w.findChild<QLabel *>(QStringLiteral("ripTime"));
    QVERIFY(ripInfo && ripNow && ripTime && !ripInfo->isVisible());
    /* What the rip panel said, as it went. */
    QStringList said;
    QTimer watch;
    QObject::connect(&watch, &QTimer::timeout, ripNow, [&] {
        if (ripInfo->isVisible() &&
            (said.isEmpty() || said.last() != ripNow->text())) {
            said << ripNow->text();
            /* What it looks like ripping, for whoever wants to see. */
            if (said.size() == 4)
                w.grab().save(QStringLiteral("gui-work/ripping.png"));
        }
    });
    watch.start(1);
    rip->trigger();
    QVERIFY(!rip->isEnabled());
    QVERIFY(ripInfo->isVisible());
    /* While it rips, the list scrolls, but nothing in it changes. */
    QVERIFY(table->isEnabled());
    QVERIFY(!(table->item(0, 0)->flags() & Qt::ItemIsUserCheckable));
    QCOMPARE(table->editTriggers(), QAbstractItemView::EditTriggers(
                                        QAbstractItemView::NoEditTriggers));
    QTRY_VERIFY_WITH_TIMEOUT(read->isEnabled(), 30000);
    watch.stop();
    /* The panel went with the rip, its last word of the last track: what
       it said on the way is not checked, as the window may take several
       of the rip's statuses at once. */
    QVERIFY(!ripInfo->isVisible());
    QVERIFY2(ripNow->text().startsWith(QStringLiteral("Track 2 (2 of 2): ")),
             qPrintable(ripNow->text()));
    QVERIFY2(ripTime->text().startsWith(QStringLiteral("100% of the rip")),
             qPrintable(ripTime->text()));
    /* No database asked: each track read again, plainly (re-read). */
    QCOMPARE(table->item(0, 6)->text(),
             QStringLiteral("Not verified, read the same 2 times"));
    /* Track 2 is flagged pre-emphasised: de-emphasised, by default. */
    QCOMPARE(table->item(1, 6)->text(),
             QStringLiteral("Not verified, read the same 2 times, "
                            "de-emphasised"));
    QCOMPARE(table->item(2, 6)->text(), QString());
    QVERIFY(QFile::exists(QStringLiteral("gui-work/rips/01.pcm")));
    QVERIFY(QFile::exists(QStringLiteral("gui-work/rips/02.pcm")));
    QVERIFY(!QFile::exists(QStringLiteral("gui-work/rips/03.pcm")));
    QVERIFY(table->item(0, 0)->flags() & Qt::ItemIsUserCheckable);
    QVERIFY(table->editTriggers() & QAbstractItemView::DoubleClicked);
    /* The log: each track's report, as the command line prints it. */
    {
        auto *log = w.findChild<QPlainTextEdit *>(QStringLiteral("log"));
        QVERIFY(log);
        QString text = log->toPlainText();
        QVERIFY2(text.contains(QStringLiteral("Ripping 2 tracks")),
                 qPrintable(text));
        QVERIFY(text.contains(QStringLiteral("Track 01: ")));
        QVERIFY(text.contains(QStringLiteral("Track 02: ")));
        QVERIFY(!text.contains(QStringLiteral("Track 03: ")));
        QVERIFY(text.contains(QStringLiteral("CRC32 ")));
    }
    QCOMPARE(QFile(QStringLiteral("gui-work/rips/02.pcm")).size(),
             qint64(1050) * 2352);
    /* What came of it, whole, under the list; and Rip can rip again, what
     * is on the disc not read again. */
    {
        auto *result = w.findChild<QLabel *>(QStringLiteral("result"));
        QVERIFY(result && result->isVisible());
        QVERIFY2(result->text().contains(
                     QStringLiteral("Done: 2 of 2 tracks read exactly.")),
                 qPrintable(result->text()));
        QVERIFY(result->text().contains(QStringLiteral("Open the folder")));
        QVERIFY(
            table->item(1, 6)->toolTip().startsWith(table->item(1, 6)->text()));
    }
    QVERIFY(rip->isEnabled());

    /* What it looks like, for whoever wants to see. */
    QVERIFY(w.grab().save(QStringLiteral("gui-work/window.png")));
}

/* What is typed over a release comes back with it, outlasts a rip, and
 * goes into the next one; a tag taken back does not. */
void TestGui::keepWhatWasTyped()
{
    QDir(QStringLiteral("gui-work/typed")).removeRecursively();
    QString conf = QStringLiteral("gui-work/typed.conf");
    writeFile(conf, "[output]\nformat = pcm\ndirectory = gui-work/typed\n"
                    "naming = %tracknumber% %title%\noverwrite = true\n"
                    "[metadata]\nproviders = cdtext\n"
                    "[verify]\nmethods = none\n");
    MainWindow w(conf);
    w.show();
    auto *drives = w.findChild<QComboBox *>(QStringLiteral("drives"));
    auto *release = w.findChild<QComboBox *>(QStringLiteral("release"));
    auto *table = w.findChild<QTableWidget *>(QStringLiteral("tracks"));
    auto *read = w.findChild<QAction *>(QStringLiteral("read"));
    auto *rip = w.findChild<QAction *>(QStringLiteral("rip"));
    auto *album = w.findChild<QLineEdit *>(QStringLiteral("album"));
    auto *date = w.findChild<QLineEdit *>(QStringLiteral("date"));
    auto *problem = w.findChild<QLabel *>(QStringLiteral("problem"));
    QVERIFY(drives && release && table && read && rip && album && date &&
            problem);
    drives->addItem(QStringLiteral("disc.cue"), image);
    drives->setCurrentIndex(drives->count() - 1);
    read->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(rip->isEnabled(), 20000);
    album->setText(QStringLiteral("Mine"));
    table->item(0, 3)->setText(QStringLiteral("My One"));
    release->setCurrentIndex(0);
    QCOMPARE(album->text(), QString());
    album->setText(QStringLiteral("Of none"));
    release->setCurrentIndex(1);
    QCOMPARE(album->text(), QStringLiteral("Mine"));
    QCOMPARE(table->item(0, 3)->text(), QStringLiteral("My One"));
    release->setCurrentIndex(0);
    QCOMPARE(album->text(), QStringLiteral("Of none"));
    release->setCurrentIndex(1);

    /* A date that is none: why, once typed, and as Rip refuses it. */
    date->setText(QStringLiteral("last year"));
    QVERIFY(!problem->isVisible());
    emit date->editingFinished();
    QVERIFY(problem->isVisible());
    QVERIFY2(problem->text().contains(QStringLiteral("last year")),
             qPrintable(problem->text()));
    QVERIFY(date->toolTip().contains(problem->text()));
    date->clear();
    QVERIFY(!problem->isVisible());
    QVERIFY(!date->toolTip().contains(QStringLiteral("last year")));

    rip->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(read->isEnabled(), 30000);
    QVERIFY(QFile::exists(QStringLiteral("gui-work/typed/01 My One.pcm")));
    QVERIFY(rip->isEnabled());
    QCOMPARE(album->text(), QStringLiteral("Mine"));
    table->item(0, 3)->setText(QStringLiteral("First"));
    table->item(1, 3)->setText(QStringLiteral("My Two"));
    rip->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(read->isEnabled(), 30000);
    QVERIFY(QFile::exists(QStringLiteral("gui-work/typed/01 First.pcm")));
    QVERIFY(QFile::exists(QStringLiteral("gui-work/typed/02 My Two.pcm")));
}

/* Closing the window, or Esc, asks before it ends a rip; stopped, the
 * disc can be ripped again. */
void TestGui::stopAndClose()
{
    QDir(QStringLiteral("gui-work/stopped")).removeRecursively();
    QString conf = QStringLiteral("gui-work/stopped.conf");
    writeFile(conf, "[output]\nformat = flac\ndirectory = gui-work/stopped\n"
                    "naming = %tracknumber%\n"
                    "[metadata]\nproviders = cdtext\n"
                    "[verify]\nmethods = none\n");
    MainWindow w(conf);
    w.show();
    auto *drives = w.findChild<QComboBox *>(QStringLiteral("drives"));
    auto *read = w.findChild<QAction *>(QStringLiteral("read"));
    auto *rip = w.findChild<QAction *>(QStringLiteral("rip"));
    auto *escape = w.findChild<QAction *>(QStringLiteral("escape"));
    auto *album = w.findChild<QLineEdit *>(QStringLiteral("album"));
    auto *result = w.findChild<QLabel *>(QStringLiteral("result"));
    QVERIFY(drives && read && rip && escape && album && result);
    drives->addItem(QStringLiteral("disc.cue"), image);
    drives->setCurrentIndex(drives->count() - 1);
    read->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(rip->isEnabled(), 20000);
    album->setText(QStringLiteral("Mine"));

    bool asked = false;
    whenAsked(QStringLiteral("closeDialog"), [&asked](QDialog *d) {
        asked = true;
        d->reject(); /* keep going */
    });
    rip->trigger();
    QVERIFY(!w.close());
    QVERIFY(asked && w.isVisible());

    /* The rip may be done before Esc: only if not, is it stopped. */
    asked = false;
    if (!read->isEnabled()) {
        whenAsked(QStringLiteral("stopDialog"), [&asked](QDialog *d) {
            asked = true;
            d->findChild<QPushButton *>(QStringLiteral("stopIt"))->click();
        });
        escape->trigger();
        QVERIFY(asked);
    }
    QTRY_VERIFY_WITH_TIMEOUT(read->isEnabled(), 30000);
    QVERIFY(rip->isEnabled() && result->isVisible());
    QCOMPARE(album->text(), QStringLiteral("Mine"));

    /* Stopped at once: said so, and Rip rips it all the same, with what
     * was typed. */
    QDir(QStringLiteral("gui-work/stopped")).removeRecursively();
    rip->trigger();
    w.findChild<QAction *>(QStringLiteral("stop"))->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(read->isEnabled(), 30000);
    QVERIFY2(result->text().startsWith(QStringLiteral("Stopped.")),
             qPrintable(result->text()));
    QVERIFY(rip->isEnabled());
    QCOMPARE(album->text(), QStringLiteral("Mine"));
    QDir(QStringLiteral("gui-work/stopped")).removeRecursively();
    rip->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(read->isEnabled(), 30000);
    QVERIFY2(result->text().startsWith(QStringLiteral("Done")),
             qPrintable(result->text()));

    /* Not ripping: closed, unasked; not for the next test to come back
     * to its disc. */
    QVERIFY(w.close());
    QFile::remove(QStringLiteral("gui-work/window.ini"));
}

/* A rip's result offers to verify its files; its cue sheet dropped on the
 * window is asked about, a disc image's opened. */
void TestGui::verifyLinkAndDrop()
{
    QDir(QStringLiteral("gui-work/link")).removeRecursively();
    QString conf = QStringLiteral("gui-work/link.conf");
    writeFile(conf, "[output]\nformat = wav\ndirectory = gui-work/link\n"
                    "naming = %tracknumber%\ndeemphasis = never\n"
                    "[metadata]\nproviders = cdtext\n"
                    "[verify]\nmethods = none\n");
    MainWindow w(conf);
    w.show();
    auto *drives = w.findChild<QComboBox *>(QStringLiteral("drives"));
    auto *read = w.findChild<QAction *>(QStringLiteral("read"));
    auto *rip = w.findChild<QAction *>(QStringLiteral("rip"));
    auto *result = w.findChild<QLabel *>(QStringLiteral("result"));
    QVERIFY(drives && read && rip && result);
    /* The image's sheet, dropped: opened and read. */
    w.openDropped(image);
    QCOMPARE(drives->currentData().toString(), image);
    QTRY_VERIFY_WITH_TIMEOUT(rip->isEnabled(), 20000);
    rip->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(read->isEnabled(), 30000);
    QVERIFY2(result->text().contains(QStringLiteral("Verify its files")),
             qPrintable(result->text()));
    emit result->linkActivated(QStringLiteral("verify"));
    QVERIFY(!read->isEnabled());
    QTRY_VERIFY_WITH_TIMEOUT(read->isEnabled(), 30000);
    /* In a window of its own, the main one as it was. */
    auto verdict = [&w] {
        auto *d = w.findChild<QDialog *>(QStringLiteral("checkDialog"));
        auto *v =
            d ? d->findChild<QLabel *>(QStringLiteral("verdict")) : nullptr;
        return v ? v->text() : QString();
    };
    QVERIFY2(verdict().contains(QStringLiteral("3 tracks read")),
             qPrintable(verdict()));
    {
        auto *d = w.findChild<QDialog *>(QStringLiteral("checkDialog"));
        auto *lines = d->findChild<QListWidget *>(QStringLiteral("checkLines"));
        QVERIFY(lines && lines->count() == 4); /* which, and each track */
        d->reject(); /* done, it closes */
        QTRY_VERIFY(!w.findChild<QDialog *>(QStringLiteral("checkDialog")));
    }
    QVERIFY(result->text().contains(QStringLiteral("Verify its files")));

    /* The rip's own sheet: which, asked. */
    const QStringList cues =
        QDir(QStringLiteral("gui-work/link"))
            .entryList({QStringLiteral("*.cue")}, QDir::Files);
    QCOMPARE(cues.size(), 1);
    bool asked = false;
    whenAsked(QStringLiteral("dropDialog"), [&asked](QDialog *d) {
        asked = true;
        d->findChild<QPushButton *>(QStringLiteral("dropVerify"))->click();
    });
    w.openDropped(QStringLiteral("gui-work/link/") + cues[0]);
    QVERIFY(asked);
    QTRY_VERIFY_WITH_TIMEOUT(read->isEnabled(), 30000);
    QVERIFY(verdict().contains(QStringLiteral("3 tracks read")));
    QCOMPARE(drives->currentData().toString(), image);
}

/* The log: folded in a new window, its button counting the warnings meant
 * for it; as it was left, the next time. */
void TestGui::details()
{
    QDir(QStringLiteral("gui-work/details")).removeRecursively();
    QDir().mkpath(QStringLiteral("gui-work/details"));
    QString conf = QStringLiteral("gui-work/details/madrip.conf");
    writeFile(conf, "[metadata]\nproviders = none\n");
    for (int time = 0; time < 2; time++) {
        MainWindow w(conf);
        w.show();
        auto *log = w.findChild<QPlainTextEdit *>(QStringLiteral("log"));
        auto *button = w.findChild<QToolButton *>(QStringLiteral("details"));
        QVERIFY(log && button);
        if (time == 0) {
            QVERIFY(!log->isVisible());
            QVERIFY(button->text().startsWith(QStringLiteral("Details")));
            w.post(MADRIP_LOG_WARNING, QStringLiteral("Look out"));
            QTRY_VERIFY(
                log->toPlainText().contains(QStringLiteral("Look out")));
            /* It, and any of the machine's own: a drive list that cannot
             * be had. */
            const int warnings =
                int(log->toPlainText().count(QStringLiteral("Warning: ")) +
                    log->toPlainText().count(QStringLiteral("Error: ")));
            QVERIFY2(button->text().contains(QString::number(warnings)),
                     qPrintable(button->text() + QLatin1Char('\n') +
                                log->toPlainText()));
            button->click();
        }
        QVERIFY(log->isVisible());
        QTRY_VERIFY(log->height() > 60);
        QCOMPARE(button->text(), QStringLiteral("Details"));
        w.close();
    }
}

/* The drive chosen stays so while it is away, over the settings' too; the
 * default, chosen, is not the same as never chosen.  A file stands for the
 * drive that comes and goes, and one that is not there. */
void TestGui::driveChoice()
{
    QDir(QStringLiteral("gui-work/choice")).removeRecursively();
    QDir().mkpath(QStringLiteral("gui-work/choice"));
    const QString conf = QStringLiteral("gui-work/choice/madrip.conf");
    const QString drive =
        QFileInfo(QStringLiteral("gui-work/choice/drive")).absoluteFilePath();
    const QString other =
        QFileInfo(QStringLiteral("gui-work/choice/other")).absoluteFilePath();
    writeFile(other, "x");
    writeFile(conf, "[drive]\ndevice = " + other.toUtf8() +
                        "\n[metadata]\nproviders = none\n");
    auto list = [](MainWindow &w) {
        return w.findChild<QComboBox *>(QStringLiteral("drives"));
    };
    {
        /* Never chosen: the settings'. */
        MainWindow w(conf);
        QCOMPARE(list(w)->currentData().toString(), other);
        /* Chosen, then gone: the default for now; back, chosen again. */
        writeFile(drive, "x");
        list(w)->addItem(QStringLiteral("A drive"), drive);
        list(w)->setCurrentIndex(list(w)->count() - 1);
        QFile::remove(drive);
        w.driveChanged(false, drive);
        QCOMPARE(list(w)->currentIndex(), 0);
        QVERIFY(list(w)->findData(drive) < 0);
        writeFile(drive, "x");
        w.driveChanged(true, drive);
        QCOMPARE(list(w)->currentData().toString(), drive);
        QFile::remove(drive);
        w.driveChanged(false, drive);
        w.close();
    }
    {
        /* The next time too, away or not. */
        MainWindow w(conf);
        QCOMPARE(list(w)->currentIndex(), 0);
        w.close();
    }
    writeFile(drive, "x");
    {
        MainWindow w(conf);
        QCOMPARE(list(w)->currentData().toString(), drive);
        /* The default, chosen: over the settings'. */
        list(w)->setCurrentIndex(0);
        w.driveChanged(true, QStringLiteral("/nonexistent/another"));
        QCOMPARE(list(w)->currentIndex(), 0);
        w.close();
    }
    {
        MainWindow w(conf);
        QCOMPARE(list(w)->currentIndex(), 0);
        w.close();
    }
}

/* Test: the tracks read and checked, nothing written; then Rip, with the
 * session kept, rips them. */
void TestGui::testDisc()
{
    QDir(QStringLiteral("gui-work/test-rips")).removeRecursively();
    QString conf = QStringLiteral("gui-work/test.conf");
    writeFile(conf, "[output]\n"
                    "format = flac\n"
                    "directory = gui-work/test-rips\n"
                    "naming = %tracknumber%\n"
                    "[metadata]\n"
                    "providers = cdtext\n"
                    "[verify]\n"
                    "methods = none\n");
    MainWindow w(conf);
    w.show();
    auto *drives = w.findChild<QComboBox *>(QStringLiteral("drives"));
    auto *table = w.findChild<QTableWidget *>(QStringLiteral("tracks"));
    auto *read = w.findChild<QAction *>(QStringLiteral("read"));
    auto *rip = w.findChild<QAction *>(QStringLiteral("rip"));
    auto *test = w.findChild<QAction *>(QStringLiteral("test"));
    QVERIFY(drives && table && read && rip && test);
    QVERIFY(!test->isEnabled());
    drives->addItem(QStringLiteral("disc.cue"), image);
    drives->setCurrentIndex(drives->count() - 1);
    read->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(test->isEnabled(), 20000);
    test->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(
        w.statusBar()->currentMessage().startsWith(QStringLiteral("Test: ")),
        60000);
    QVERIFY2(w.statusBar()->currentMessage().contains(
                 QStringLiteral("3 of 3 tracks read exactly; nothing was "
                                "written")),
             qPrintable(w.statusBar()->currentMessage()));
    /* The session is kept: it rips without reading the disc again. */
    QVERIFY(rip->isEnabled() && test->isEnabled());
    QVERIFY(table->item(0, 6)->text().startsWith(QStringLiteral("Not "
                                                                "verified")));
    QDir out(QStringLiteral("gui-work/test-rips"));
    QVERIFY2(!out.exists() || out.entryList(QDir::AllEntries |
                                            QDir::NoDotAndDotDot | QDir::Hidden)
                                  .isEmpty(),
             qPrintable(out.entryList().join(QLatin1Char(' '))));
    rip->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(
        w.statusBar()->currentMessage().startsWith(QStringLiteral("Done")),
        60000);
    QVERIFY2(w.statusBar()->currentMessage().contains(
                 QStringLiteral("3 of 3 tracks read exactly")),
             qPrintable(w.statusBar()->currentMessage()));
    QVERIFY(!out.entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty());
}

void TestGui::settingsKeepTheFile()
{
    madrip_error err;
    madrip_ctx *ctx = madrip_ctx_new(&err);
    QVERIFY2(ctx, err.message);
    QString conf = QStringLiteral("gui-work/kept.conf");
    QByteArray text = "# Mine, as I wrote it.\n"
                      "[output]\n"
                      "format=pcm\n"
                      "\n"
                      "[drive]\n"
                      "Paranoia = Overlap\n"
                      "[verify]\n"
                      "methods = ctdb, accuraterip\n"
                      "[tags]\n"
                      "COMMENT = kept\n";
    writeFile(conf, text);
    {
        SettingsDialog d(ctx, conf, conf);
        auto *buttons = d.findChild<QDialogButtonBox *>();
        QVERIFY(buttons);
        buttons->button(QDialogButtonBox::Save)->click();
        QCOMPARE(d.result(), int(QDialog::Accepted));
    }
    /* Nothing changed, so nothing was rewritten. */
    QCOMPARE(readFile(conf), text);

    /* An empty field, clicked into, gets its default; left unchanged, it
     * is empty again; changed, it keeps the change. */
    {
        SettingsDialog d(ctx, conf, conf);
        d.show();
        QVERIFY(QTest::qWaitForWindowExposed(&d));
        auto *file = d.findChild<QLineEdit *>(QStringLiteral("cover/file"));
        QVERIFY(file && file->text().isEmpty());
        QListWidget *pages = showSettingsPage(d, "Tags and cover");
        QVERIFY(pages);
        file->setFocus();
        QTRY_COMPARE(file->text(), QStringLiteral("cover"));
        pages->setFocus();
        QTRY_VERIFY(file->text().isEmpty());
        file->setFocus();
        QTRY_COMPARE(file->text(), QStringLiteral("cover"));
        file->setText(QStringLiteral("folder"));
        pages->setFocus();
        QTRY_VERIFY(!file->hasFocus());
        QCOMPARE(file->text(), QStringLiteral("folder"));
    }

    /* Whole numbers: boxes kept to their range, their least value
     * "Default"; with words beside them where they take words. */
    {
        SettingsDialog d(ctx, conf, conf);
        auto *retries =
            d.findChild<QSpinBox *>(QStringLiteral("drive/retries"));
        QVERIFY(retries);
        QCOMPARE(retries->value(), retries->minimum());
        QCOMPARE(retries->specialValueText(), QStringLiteral("Default (20)"));
        QCOMPARE(retries->maximum(), 1000);
        retries->setValue(5000); /* past its range: its most */
        QCOMPARE(retries->value(), 1000);
        retries->setValue(30);
        auto *level = d.findChild<QSpinBox *>(
            QStringLiteral("format.flac/compression-level"));
        QVERIFY(level);
        QCOMPARE(level->maximum(), 8);
        QCOMPARE(level->minimum(), -1); /* 0 less one: Default (8) */
        level->setValue(5);
        /* WAV's tags: off unless asked. */
        auto *wavTags =
            d.findChild<QCheckBox *>(QStringLiteral("format.wav/tags"));
        QVERIFY(wavTags);
        QVERIFY(!wavTags->isChecked());
        wavTags->setChecked(true);
        auto *speed = d.findChild<QWidget *>(QStringLiteral("drive/speed"));
        QVERIFY(speed);
        auto *words = speed->findChild<QComboBox *>();
        auto *number = speed->findChild<QSpinBox *>();
        QVERIFY(words && number && !number->isEnabled());
        words->setCurrentIndex(words->findData(QStringLiteral("#")));
        QVERIFY(number->isEnabled());
        number->setValue(8);
        d.findChild<QDialogButtonBox *>()
            ->button(QDialogButtonBox::Save)
            ->click();
        QCOMPARE(d.result(), int(QDialog::Accepted));
    }
    /* The language: those the window speaks, by their own names. */
    {
        SettingsDialog d(ctx, conf, conf);
        auto *language =
            d.findChild<QComboBox *>(QStringLiteral("gui/language"));
        QVERIFY(language);
        QCOMPARE(language->currentData().toString(),
                 QString()); /* the system's */
        QVERIFY(language->findData(QStringLiteral("en")) > 0);
#ifdef MADRIP_GUI_TRANSLATIONS
        int el = language->findData(QStringLiteral("el"));
        QVERIFY(el > 0);
        QCOMPARE(language->itemText(el), QStringLiteral("Ελληνικά (el)"));
        language->setCurrentIndex(el);
#else
        language->setCurrentIndex(language->findData(QStringLiteral("en")));
#endif
        d.findChild<QDialogButtonBox *>()
            ->button(QDialogButtonBox::Save)
            ->click();
    }
#ifdef MADRIP_GUI_TRANSLATIONS
    QVERIFY(readFile(conf).contains("language = el\n"));
#endif
    {
        QByteArray saved = readFile(conf);
        QVERIFY(saved.contains("retries = 30\n"));
        QVERIFY(saved.contains("speed = 8\n"));
        QVERIFY(saved.contains("compression-level = 5\n"));
        QVERIFY(saved.contains("[format.wav]\ntags = true\n"));
    }

    /* Each page, as it looks. */
    {
        SettingsDialog d(ctx, conf, conf);
        auto *pages = d.findChild<QListWidget *>(QStringLiteral("pageList"));
        QVERIFY(pages);
        d.show();
        QVERIFY(QTest::qWaitForWindowExposed(&d));
        for (int i = 0; i < pages->count(); i++) {
            pages->setCurrentRow(i);
            QVERIFY(
                d.grab().save(QStringLiteral("gui-work/settings-%1.png")
                                  .arg(pages->item(i)->text().toLower().replace(
                                      QLatin1Char(' '), QLatin1Char('-')))));
        }
    }

    /* The verification methods: the file's, checked, in its order;
     * AccurateRip moved first, the CTDB left out, saved. */
    {
        SettingsDialog d(ctx, conf, conf);
        auto *list =
            d.findChild<QListWidget *>(QStringLiteral("verify/methods"));
        QVERIFY(list);
        QCOMPARE(list->count(), 2);
        QStringList order;
        for (int i = 0; i < list->count(); i++)
            order << list->item(i)->data(Qt::UserRole).toString() +
                         (list->item(i)->checkState() == Qt::Checked
                              ? QStringLiteral("+")
                              : QStringLiteral("-"));
        QCOMPARE(order, (QStringList{QStringLiteral("ctdb+"),
                                     QStringLiteral("accuraterip+")}));
        list->setCurrentRow(1);
        QToolButton *up = nullptr;
        /* The list's own, beside it (the providers' list has some too). */
        for (auto *b : list->parentWidget()->findChildren<QToolButton *>())
            if (b->arrowType() == Qt::UpArrow)
                up = b;
        QVERIFY(up);
        up->click();
        list->item(1)->setCheckState(Qt::Unchecked); /* the CTDB */
        d.findChild<QDialogButtonBox *>()
            ->button(QDialogButtonBox::Save)
            ->click();
        QCOMPARE(d.result(), int(QDialog::Accepted));
    }
    QVERIFY(readFile(conf).contains("methods = accuraterip\n"));

    /* The ways to notice discs: this system's, as this build has them,
     * ticked by default; none ticked saves none. */
    {
        SettingsDialog d(ctx, conf, conf);
        auto *list =
            d.findChild<QListWidget *>(QStringLiteral("gui/notice-discs"));
        QVERIFY(list);
        QStringList offered, expected;
        for (int i = 0; i < list->count(); i++) {
            offered << list->item(i)->data(Qt::UserRole).toString();
            QCOMPARE(list->item(i)->checkState(), Qt::Checked);
        }
        for (size_t m = 0; madrip_watch_method_get(m); m++)
            if (madrip_watch_method_get(m)->available)
                expected << QString::fromUtf8(madrip_watch_method_get(m)->name);
        QCOMPARE(offered, expected);
        for (int i = 0; i < list->count(); i++)
            list->item(i)->setCheckState(Qt::Unchecked);
        d.findChild<QDialogButtonBox *>()
            ->button(QDialogButtonBox::Save)
            ->click();
        QCOMPARE(d.result(), int(QDialog::Accepted));
    }
    QVERIFY2(readFile(conf).contains("notice-discs = none\n"),
             readFile(conf).constData());

    /* The providers and the formats: this build's, ticked as the file
     * has them (no providers: the default's), by name; the formats with
     * no order to keep, so no buttons. */
    {
        SettingsDialog d(ctx, conf, conf);
        auto *providers =
            d.findChild<QListWidget *>(QStringLiteral("metadata/providers"));
        auto *formats =
            d.findChild<QListWidget *>(QStringLiteral("output/format"));
        QVERIFY(providers && formats);
        QStringList on;
        for (int i = 0; i < providers->count(); i++)
            if (providers->item(i)->checkState() == Qt::Checked)
                on << providers->item(i)->data(Qt::UserRole).toString();
        QVERIFY(on.contains(QStringLiteral("cdtext")));
        QStringList ticked;
        for (int i = 0; i < formats->count(); i++)
            if (formats->item(i)->checkState() == Qt::Checked)
                ticked << formats->item(i)->data(Qt::UserRole).toString();
        QCOMPARE(ticked, QStringList{QStringLiteral("pcm")});
        bool arrows = false;
        for (auto *b : formats->parentWidget()->findChildren<QToolButton *>())
            arrows |= b->arrowType() != Qt::NoArrow;
        QVERIFY(!arrows);
        /* WAV ticked too: both written. */
        for (int i = 0; i < formats->count(); i++)
            if (formats->item(i)->data(Qt::UserRole) == QStringLiteral("wav"))
                formats->item(i)->setCheckState(Qt::Checked);
        d.findChild<QDialogButtonBox *>()
            ->button(QDialogButtonBox::Save)
            ->click();
        QCOMPARE(d.result(), int(QDialog::Accepted));
    }
    QVERIFY(readFile(conf).contains("format=pcm,wav\n") ||
            readFile(conf).contains("format = pcm,wav\n") ||
            readFile(conf).contains("format=wav,pcm\n") ||
            readFile(conf).contains("format = wav,pcm\n"));
    madrip_ctx_free(ctx);
}

/* Every setting has a place in the window, its own words and, for a
 * choice, each word's; saved untouched, a file with nothing in it gets
 * nothing, and a default the file names stays. */
void TestGui::settingsInWords()
{
    madrip_error err;
    madrip_ctx *ctx = madrip_ctx_new(&err);
    QVERIFY2(ctx, err.message);
    QString conf = QStringLiteral("gui-work/words.conf");
    writeFile(conf, "");
    {
        SettingsDialog d(ctx, conf, conf);
        for (size_t i = 0; madrip_config_schema_get(i); i++) {
            const madrip_config_key *k = madrip_config_schema_get(i);
            if (!strcmp(k->section, "cli"))
                continue;
            QString id = QStringLiteral("%1/%2").arg(
                QString::fromUtf8(k->section), QString::fromUtf8(k->key));
            QVERIFY2(!settingLabel(id).isEmpty(), qPrintable(id));
            QVERIFY2(d.findChild<QWidget *>(id), qPrintable(id));
            if (k->type == MADRIP_CONFIG_TYPE_CHOICE)
                for (const QString &w :
                     QString::fromUtf8(k->values).split(QLatin1Char('|')))
                    QVERIFY2(!settingChoice(id, w).isEmpty(),
                             qPrintable(id + QLatin1Char('=') + w));
        }
        /* The formats' and providers' options too. */
        auto check = [&d](const char *kind, const char *name,
                          const char *options) {
            for (const QString &line : QString::fromUtf8(options).split(
                     QLatin1Char('\n'), Qt::SkipEmptyParts)) {
                QString id =
                    QStringLiteral("%1.%2/%3")
                        .arg(QLatin1String(kind), QString::fromUtf8(name),
                             line.section(QLatin1Char('='), 0, 0));
                QVERIFY2(!settingLabel(id).isEmpty(), qPrintable(id));
                QVERIFY2(d.findChild<QWidget *>(id), qPrintable(id));
            }
        };
        for (size_t i = 0; madrip_encoder_get(ctx, i); i++)
            if (madrip_encoder_get(ctx, i)->available)
                check("format", madrip_encoder_get(ctx, i)->name,
                      madrip_encoder_get(ctx, i)->options);
        for (size_t i = 0; madrip_provider_get(i); i++)
            if (madrip_provider_get(i)->available)
                check("metadata", madrip_provider_get(i)->name,
                      madrip_provider_get(i)->options);
        /* The servers used without one set, not "not set". */
        QCOMPARE(d.findChild<QLineEdit *>(QStringLiteral("ctdb/server"))
                     ->placeholderText(),
                 QStringLiteral(MADRIP_CTDB_SERVER));
        /* The format chosen shows its options. */
        auto *formats =
            d.findChild<QListWidget *>(QStringLiteral("output/format"));
        QVERIFY(formats && showSettingsPage(d, "Formats"));
        d.show();
        QVERIFY(QTest::qWaitForWindowExposed(&d));
        for (const char *name : {"flac", "wav"}) {
            for (int i = 0; i < formats->count(); i++)
                if (formats->item(i)->data(Qt::UserRole) == QLatin1String(name))
                    formats->setCurrentRow(i);
            QCOMPARE(d.findChild<QWidget *>(QStringLiteral("format.wav/tags"))
                         ->isVisible(),
                     !strcmp(name, "wav"));
            QCOMPARE(
                d.findChild<QWidget *>(QStringLiteral("format.flac/verify"))
                    ->isVisible(),
                !strcmp(name, "flac"));
        }
        d.findChild<QDialogButtonBox *>()
            ->button(QDialogButtonBox::Save)
            ->click();
        QCOMPARE(d.result(), int(QDialog::Accepted));
    }
    QCOMPARE(readFile(conf), QByteArray());

    QByteArray text = "[drive]\nsecure-read = re-read\nspeed = auto\n"
                      "[replaygain]\npeak = sample\n";
    writeFile(conf, text);
    {
        SettingsDialog d(ctx, conf, conf);
        d.findChild<QDialogButtonBox *>()
            ->button(QDialogButtonBox::Save)
            ->click();
    }
    QCOMPARE(readFile(conf), text);
    /* The default chosen again: the setting out of the file. */
    {
        SettingsDialog d(ctx, conf, conf);
        auto *peak =
            d.findChild<QComboBox *>(QStringLiteral("replaygain/peak"));
        QVERIFY(peak);
        QCOMPARE(peak->currentText(), QStringLiteral("Sample peak"));
        peak->setCurrentText(QStringLiteral("True peak (default)"));
        d.findChild<QDialogButtonBox *>()
            ->button(QDialogButtonBox::Save)
            ->click();
    }
    QVERIFY(!readFile(conf).contains("peak"));

    /* What cannot be saved is shown, on its page. */
    {
        SettingsDialog d(ctx, conf, conf);
        d.show();
        QVERIFY(QTest::qWaitForWindowExposed(&d));
        auto *tags = d.findChild<QPlainTextEdit *>(QStringLiteral("tags"));
        QVERIFY(tags && !tags->isVisible());
        tags->setPlainText(QStringLiteral("no value"));
        QTimer::singleShot(25, qApp, [] {
            if (auto *box = qobject_cast<QMessageBox *>(
                    QApplication::activeModalWidget()))
                box->accept();
        });
        d.findChild<QDialogButtonBox *>()
            ->button(QDialogButtonBox::Save)
            ->click();
        QCOMPARE(d.result(), int(QDialog::Rejected));
        QVERIFY(tags->isVisible());
    }
    madrip_ctx_free(ctx);
}

/* Settings, Naming: what the templates make of the disc in the window is
 * what a rip then writes, one file or several; of an album made up
 * without a disc; and a template that is not one says why. */
void TestGui::namesShown()
{
    QString conf = QStringLiteral("gui-work/names.conf");
    for (bool single : {false, true}) {
        const QString out = single ? QStringLiteral("gui-work/names-one")
                                   : QStringLiteral("gui-work/names");
        QDir(out).removeRecursively();
        writeFile(conf, QStringLiteral("[output]\n"
                                       "format = wav\n"
                                       "directory = %1\n"
                                       "single-file = %2\n"
                                       "naming = %album artist%/%album%"
                                       "[ %mood%][ %codec%]/%tracknumber% of "
                                       "%totaltracks% - %title%\n"
                                       "album-naming = $upper(%album%) "
                                       "%musicbrainz_discid%\n"
                                       "[metadata]\n"
                                       "providers = cdtext\n"
                                       "[tags]\n"
                                       "MOOD = calm\n"
                                       "[verify]\n"
                                       "methods = none\n")
                            .arg(out, single ? QStringLiteral("true")
                                             : QStringLiteral("false"))
                            .toUtf8());
        MainWindow w(conf);
        w.show();
        auto *drives = w.findChild<QComboBox *>(QStringLiteral("drives"));
        auto *rip = w.findChild<QAction *>(QStringLiteral("rip"));
        auto *table = w.findChild<QTableWidget *>(QStringLiteral("tracks"));
        QVERIFY(drives && rip && table);
        drives->addItem(QStringLiteral("disc.cue"), image);
        drives->setCurrentIndex(drives->count() - 1);
        w.findChild<QAction *>(QStringLiteral("read"))->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(rip->isEnabled(), 20000);
        /* Typed over the release's: a / in a title is a character. */
        table->item(0, 3)->setText(QStringLiteral("One/Two?"));
        auto *typed = w.findChild<QLineEdit *>(QStringLiteral("album"));
        QVERIFY(typed);
        typed->setText(QStringLiteral("Typed"));

        QString track, album;
        QTimer look;
        look.setInterval(50);
        connect(&look, &QTimer::timeout, &w, [&track, &album] {
            auto *d = qobject_cast<SettingsDialog *>(
                QApplication::activeModalWidget());
            if (!d)
                return;
            track = d->findChild<QLabel *>(QStringLiteral("example/naming"))
                        ->text();
            album =
                d->findChild<QLabel *>(QStringLiteral("example/album-naming"))
                    ->text();
            d->reject();
        });
        look.start();
        w.findChild<QAction *>(QStringLiteral("settings"))->trigger();
        look.stop();
        QVERIFY2(track.contains(QStringLiteral("Typed calm WAV")),
                 qPrintable(track));

        rip->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(
            w.statusBar()->currentMessage().startsWith(QStringLiteral("Done")),
            60000);
        QVERIFY2(QFile::exists(out + QLatin1Char('/') + track),
                 qPrintable(track));
        QVERIFY(album.endsWith(QStringLiteral(".cue and .log")));
        album.chop(int(strlen(" and .log")));
        QVERIFY2(QFile::exists(out + QLatin1Char('/') + album),
                 qPrintable(album));
    }

    madrip_error err;
    madrip_ctx *ctx = madrip_ctx_new(&err);
    QVERIFY2(ctx, err.message);
    writeFile(conf, "[output]\nformat = wav\n");
    {
        SettingsDialog d(ctx, conf, conf);
        auto *naming =
            d.findChild<QPlainTextEdit *>(QStringLiteral("output/naming"));
        auto *shown = d.findChild<QLabel *>(QStringLiteral("example/naming"));
        auto *restore =
            d.findChild<QPushButton *>(QStringLiteral("default/naming"));
        QVERIFY(naming && shown && restore);
        auto text = [shown] {
            return QDir::fromNativeSeparators(shown->text());
        };
        const QString first = text();
        QCOMPARE(first, QStringLiteral("The Examples - First Album (1996) "
                                       "[CD WAV] {Example Records EX 001}/"
                                       "01 - Opening Song.wav"));
        QVERIFY(!restore->isEnabled());
        naming->setPlainText(QStringLiteral("%artist%/\n%title%"));
        QCOMPARE(text(), QStringLiteral("The Examples/Opening Song.wav"));
        naming->setPlainText(QStringLiteral("$nope(%title%)"));
        QVERIFY2(text().contains(QStringLiteral("$nope")), qPrintable(text()));
        QVERIFY(restore->isEnabled());
        restore->click();
        QCOMPARE(text(), first);
        QVERIFY(!restore->isEnabled());
    }
    madrip_ctx_free(ctx);
}

/* A box not ticked is seen in the dark: its outline stands out from what
 * is around it, in a list too. */
void TestGui::darkBoxes()
{
    applyTheme(Theme::Dark);
    {
        QCheckBox box;
        QStyleOptionButton option;
        option.initFrom(&box);
        option.rect = QRect(0, 0, 13, 13);
        for (auto element : {QStyle::PE_IndicatorCheckBox,
                             QStyle::PE_IndicatorItemViewItemCheck}) {
            QImage drawn(13, 13, QImage::Format_RGB32);
            const QColor around = option.palette.color(QPalette::Base);
            drawn.fill(around);
            QPainter painter(&drawn);
            option.state = QStyle::State_Enabled | QStyle::State_Off;
            QApplication::style()->drawPrimitive(element, &option, &painter,
                                                 &box);
            painter.end();
            QVERIFY(drawn.pixelColor(0, 6).lightness() >
                    around.lightness() + 60);
        }
    }
    applyTheme(Theme::Auto);
}

void TestGui::themes()
{
    /* The icon, in every size, from the program's resources. */
    MainWindow::setUpApplication();
    QIcon icon = QApplication::windowIcon();
    QCOMPARE(icon.availableSizes().size(), 7);
    QVERIFY(!icon.pixmap(16, 16).isNull());

    /* Dark and light, as the settings say; then back, without the file. */
    QString conf = QStringLiteral("gui-work/theme.conf");
    writeFile(conf, "[gui]\ntheme = dark\n");
    {
        MainWindow w(conf);
        QVERIFY(themeIsDark());
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        /* Each widget has the palette, not only the application. */
        auto *table = w.findChild<QTableWidget *>(QStringLiteral("tracks"));
        QTRY_VERIFY(table->palette().color(QPalette::Base).lightness() < 128);
        QVERIFY(w.grab().save(QStringLiteral("gui-work/window-dark.png")));
    }
    writeFile(conf, "[gui]\ntheme = Light\n");
    {
        MainWindow w(conf);
        QVERIFY(!themeIsDark());
    }
    applyTheme(Theme::Dark);
    QVERIFY(themeIsDark());
    applyTheme(Theme::Auto); /* offscreen has no scheme: light */
    QVERIFY(!themeIsDark());

    /* The settings dialog has the theme, under Window. */
    madrip_error err;
    madrip_ctx *ctx = madrip_ctx_new(&err);
    QVERIFY2(ctx, err.message);
    {
        SettingsDialog d(ctx, conf, conf);
        QVERIFY(showSettingsPage(d, "Window"));
        d.show();
        QVERIFY(QTest::qWaitForWindowExposed(&d));
        QVERIFY(
            d.findChild<QComboBox *>(QStringLiteral("gui/theme"))->isVisible());
    }
    madrip_ctx_free(ctx);
}

/* The README's picture (docs/images/window.png): the test disc read, its
 * CD-Text release chosen, ready to rip into ~/Music (nothing is ripped). */
void TestGui::readmeScreenshot()
{
    QString conf = QStringLiteral("gui-work/readme.conf");
    writeFile(conf, "[output]\n"
                    "directory = ~/Music\n"
                    "[metadata]\n"
                    "providers = cdtext\n"
                    "[verify]\n"
                    "methods = none\n");
    MainWindow w(conf);
    auto *drives = w.findChild<QComboBox *>(QStringLiteral("drives"));
    auto *rip = w.findChild<QAction *>(QStringLiteral("rip"));
    QVERIFY(drives && rip);
    w.show();
    w.resize(qMax(860, w.minimumWidth()), 600);
    QVERIFY(QTest::qWaitForWindowExposed(&w));
    drives->addItem(QStringLiteral("disc.cue"), image);
    drives->setCurrentIndex(drives->count() - 1);
    w.findChild<QAction *>(QStringLiteral("read"))->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(rip->isEnabled(), 20000);
    auto *where = w.findChild<QLabel *>(QStringLiteral("destination"));
    /* ~ for the home folder, but on Windows, which shows the path. */
    QVERIFY(where);
#ifdef Q_OS_WIN
    QVERIFY2(where->toolTip().contains(QStringLiteral("Music")),
             qPrintable(where->toolTip()));
#else
    QVERIFY2(where->text().contains(QStringLiteral("~/Music")),
             qPrintable(where->text()));
#endif
    QVERIFY(w.grab().save(QStringLiteral("gui-work/readme.png")));
}

void TestGui::icons()
{
    /* madrip's own: each SVG there, read and recoloured, where Qt can
     * read SVG at all. */
    if (!drawnIconsAvailable())
        QSKIP("no SVG plugin");
    for (Glyph g :
         {Glyph::Refresh, Glyph::Open, Glyph::Stop, Glyph::Eject, Glyph::Play,
          Glyph::PlaybackStop, Glyph::Menu, Glyph::Rip}) {
        QImage drawn = drawnIcon(g).pixmap(QSize(24, 24)).toImage();
        QVERIFY(!drawn.isNull());
        bool inked = false;
        for (int y = 0; y < drawn.height() && !inked; y++)
            for (int x = 0; x < drawn.width() && !inked; x++)
                inked = qAlpha(drawn.pixel(x, y)) > 128;
        QVERIFY2(inked, qPrintable(QString::number(static_cast<int>(g))));
    }
}

void TestGui::about()
{
    AboutDialog d;
    auto *table = d.findChild<QTableWidget *>(QStringLiteral("libraries"));
    QVERIFY(table);
    QStringList names;
    for (int i = 0; i < table->rowCount(); i++) {
        names << table->item(i, 0)->text();
        QVERIFY(!table->item(i, 1)->text().isEmpty());
        QVERIFY(!table->item(i, 2)->text().isEmpty());
    }
    for (const char *name :
         {"libcdio", "libcdio-paranoia", "libebur128", "cJSON", "Qt"})
        QVERIFY2(names.contains(QLatin1String(name)), name);
    /* madrip's own libraries are madrip, not libraries it uses. */
    for (const QString &name : names)
        QVERIFY2(!name.startsWith(QLatin1String("libmadrip")),
                 qPrintable(name));
    /* Each one's copyright notice and license. */
    for (const QString &name : names)
        QVERIFY2(AboutDialog::notice(name).length() > 100, qPrintable(name));
    QVERIFY(AboutDialog::notice(QStringLiteral("libFLAC"))
                .contains(QStringLiteral("Xiph.Org Foundation")));
    QVERIFY(AboutDialog::notice(QStringLiteral("libFLAC"))
                .contains(QStringLiteral("Copyright (c) 2002, Xiph.org")));
    QVERIFY(AboutDialog::notice(QStringLiteral("Qt"))
                .contains(QStringLiteral("GNU LESSER GENERAL PUBLIC LICENSE")));
    QVERIFY(AboutDialog::notice(QStringLiteral("libcurl"))
                .contains(QStringLiteral("Daniel Stenberg")));
    /* What Copy puts on the clipboard: as madrip --version prints. */
    QString text = AboutDialog::versions();
    QVERIFY(text.startsWith(QStringLiteral("madrip ") +
                            QString::fromUtf8(madrip_version())));
    QVERIFY(text.contains(QStringLiteral("libcdio ")));
    QVERIFY(
        text.contains(QStringLiteral("Copyright \u00a9 " MADRIP_COPYRIGHT_YEARS
                                     " " MADRIP_COPYRIGHT_HOLDER)));
    MainWindow::setUpApplication(); /* the icon and texts it shows */
    /* The tabs: AUTHORS and COPYING from the program's resources. */
    QCOMPARE(AboutDialog::authors(),
             QStringList{QStringLiteral("Nicos Panayides")});
    {
        AboutDialog tabbed;
        auto *tabs = tabbed.findChild<QTabWidget *>(QStringLiteral("tabs"));
        QVERIFY(tabs);
        QStringList titles;
        for (int i = 0; i < tabs->count(); i++)
            titles << tabs->tabText(i);
        QCOMPARE(titles, (QStringList{QStringLiteral("About"),
                                      QStringLiteral("Authors"),
                                      QStringLiteral("Libraries"),
                                      QStringLiteral("License")}));
        auto *license =
            tabbed.findChild<QPlainTextEdit *>(QStringLiteral("license"));
        QVERIFY(license && license->toPlainText().contains(
                               QStringLiteral("GNU GENERAL PUBLIC LICENSE")));
        auto *authors =
            tabbed.findChild<QListWidget *>(QStringLiteral("authors"));
        QVERIFY(authors && authors->count() == 1);
    }
    AboutDialog shown;
    shown.show();
    QVERIFY(QTest::qWaitForWindowExposed(&shown));
    QVERIFY(shown.grab().save(QStringLiteral("gui-work/about.png")));
    auto *tabs = shown.findChild<QTabWidget *>(QStringLiteral("tabs"));
    tabs->setCurrentIndex(2);
    QVERIFY(shown.grab().save(QStringLiteral("gui-work/about-libraries.png")));
}

/* Track 0, what is before track 1: a row of its own, ripped with track
 * 1; a file if it is audio, the cue sheet's PREGAP if silence. */
void TestGui::hiddenTrack()
{
    QString dir = QFileInfo(image).absolutePath();
    struct {
        const char *cue, *status;
        bool file;
    } discs[] = {{"htoa.cue", "Not verified", true},
                 {"htoa-silent.cue", "Silence: the cue sheet's PREGAP", false}};
    for (const auto &d : discs) {
        QString out =
            QStringLiteral("gui-work/hidden-") + QString::fromLatin1(d.cue);
        QString conf = out + QStringLiteral(".conf");
        writeFile(conf, QByteArray("[output]\nformat = pcm\ndirectory = ") +
                            out.toUtf8() +
                            "\nnaming = %tracknumber%\n"
                            "[metadata]\nproviders = none\n"
                            "[verify]\nmethods = none\n");
        MainWindow w(conf);
        auto *drives = w.findChild<QComboBox *>(QStringLiteral("drives"));
        auto *table = w.findChild<QTableWidget *>(QStringLiteral("tracks"));
        auto *read = w.findChild<QAction *>(QStringLiteral("read"));
        auto *rip = w.findChild<QAction *>(QStringLiteral("rip"));
        drives->addItem(QString::fromLatin1(d.cue),
                        dir + QLatin1Char('/') + QString::fromLatin1(d.cue));
        drives->setCurrentIndex(drives->count() - 1);
        read->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(rip->isEnabled(), 20000);
        QCOMPARE(table->rowCount(), 4);
        QCOMPARE(table->item(0, 2)->text(), QStringLiteral("0"));
        QCOMPARE(table->item(0, 3)->text(),
                 QStringLiteral("Gap before track 1")); /* under 3 s */
        QVERIFY2(table->item(0, 5)->text().endsWith(QStringLiteral(" s")),
                 qPrintable(table->item(0, 5)->text()));
        /* Its tick follows track 1's. */
        table->item(1, 0)->setCheckState(Qt::Unchecked);
        QCOMPARE(table->item(0, 0)->checkState(), Qt::Unchecked);
        table->item(1, 0)->setCheckState(Qt::Checked);
        QCOMPARE(table->item(0, 0)->checkState(), Qt::Checked);
        rip->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(read->isEnabled(), 30000);
        QCOMPARE(table->item(0, 6)->text(), QString::fromLatin1(d.status));
        QCOMPARE(QFile::exists(out + QStringLiteral("/00.pcm")), d.file);
        QVERIFY(QFile::exists(out + QStringLiteral("/01.pcm")));
    }
}

/* Tags typed over the release's: the album's fields, a track's title. */
void TestGui::editMetadata()
{
    QString conf = QStringLiteral("gui-work/edit.conf");
    writeFile(conf, "[output]\nformat = pcm\ndirectory = gui-work/edited\n"
                    "naming = %tracknumber% - %title%\n"
                    "[metadata]\nproviders = cdtext\n"
                    "[verify]\nmethods = none\n");
    MainWindow w(conf);
    auto *drives = w.findChild<QComboBox *>(QStringLiteral("drives"));
    auto *table = w.findChild<QTableWidget *>(QStringLiteral("tracks"));
    auto *album = w.findChild<QLineEdit *>(QStringLiteral("album"));
    auto *artist = w.findChild<QLineEdit *>(QStringLiteral("albumartist"));
    auto *read = w.findChild<QAction *>(QStringLiteral("read"));
    auto *rip = w.findChild<QAction *>(QStringLiteral("rip"));
    QVERIFY(album && artist);
    QVERIFY(!album->isEnabled()); /* nothing to edit yet */
    drives->addItem(QStringLiteral("disc.cue"), image);
    drives->setCurrentIndex(drives->count() - 1);
    read->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(rip->isEnabled(), 20000);
    QVERIFY(album->isEnabled());
    QCOMPARE(album->text(), QStringLiteral("Noise Café"));
    QCOMPARE(artist->text(), QStringLiteral("The Testers"));
    QVERIFY(table->item(1, 3)->flags() & Qt::ItemIsEditable);

    album->setText(QStringLiteral("Edited Album"));
    table->item(1, 3)->setText(QStringLiteral("Edited Two"));
    /* A genre and a date MusicBrainz would not take: no rip. */
    auto *genre = w.findChild<QLineEdit *>(QStringLiteral("genre"));
    auto *date = w.findChild<QLineEdit *>(QStringLiteral("date"));
    QVERIFY(genre && date && genre->completer());
    genre->setText(QStringLiteral("Hip Hop; nonsense"));
    QVERIFY(!genre->property("problem").toString().isEmpty());
    rip->trigger();
    QVERIFY(w.statusBar()->currentMessage().contains(
        QStringLiteral("MusicBrainz's genres")));
    QVERIFY(rip->isEnabled());
    genre->setText(QStringLiteral("Hip Hop; jazz"));
    date->setText(QStringLiteral("2001-02-29"));
    rip->trigger();
    QVERIFY(w.statusBar()->currentMessage().contains(QStringLiteral("date")));
    date->setText(QStringLiteral("2001-02"));
    QVERIFY(genre->property("problem").toString().isEmpty());

    /* The settings changed, the disc read stays: WAV, not PCM, with the
     * edits kept. */
    bool saved = false;
    QTimer settle;
    settle.setInterval(50);
    connect(&settle, &QTimer::timeout, &w, [&saved] {
        auto *d =
            qobject_cast<SettingsDialog *>(QApplication::activeModalWidget());
        if (saved || !d)
            return;
        auto *formats =
            d->findChild<QListWidget *>(QStringLiteral("output/format"));
        for (int i = 0; formats && i < formats->count(); i++) {
            QString f = formats->item(i)->data(Qt::UserRole).toString();
            formats->item(i)->setCheckState(
                f == QLatin1String("wav") ? Qt::Checked : Qt::Unchecked);
        }
        saved = formats != nullptr;
        d->findChild<QDialogButtonBox *>()
            ->button(QDialogButtonBox::Save)
            ->click();
    });
    settle.start();
    w.findChild<QAction *>(QStringLiteral("settings"))->trigger();
    settle.stop();
    QVERIFY(saved);
    QVERIFY(readFile(conf).contains("format = wav\n"));
    QTRY_VERIFY(rip->isEnabled());
    QCOMPARE(album->text(), QStringLiteral("Edited Album"));
    QCOMPARE(table->item(1, 3)->text(), QStringLiteral("Edited Two"));
    QCOMPARE(w.statusBar()->currentMessage(),
             QStringLiteral("Settings saved."));

    rip->trigger(); /* the whole disc, for its cue sheet */
    QTRY_VERIFY_WITH_TIMEOUT(read->isEnabled(), 30000);
    QVERIFY(
        QFile::exists(QStringLiteral("gui-work/edited/02 - Edited Two.wav")));
    QVERIFY(
        !QFile::exists(QStringLiteral("gui-work/edited/02 - Edited Two.pcm")));
    QVERIFY(QFile::exists(
        QStringLiteral("gui-work/edited/The Testers - Edited Album.log")));
    QFile cue(QStringLiteral("gui-work/edited/The Testers - Edited Album.cue"));
    QVERIFY(cue.open(QIODevice::ReadOnly));
    QByteArray sheet = cue.readAll();
    QVERIFY2(sheet.contains("REM GENRE \"hip hop\"") &&
                 sheet.contains("REM DATE 2001\r\n"),
             sheet.left(200).constData());
}

/* The tags dialog: every tag of the album's and the tracks', changed,
 * added and taken out; the title it changes in the track list too. */
void TestGui::tagDialog()
{
    QDir(QStringLiteral("gui-work/tagged")).removeRecursively();
    QString conf = QStringLiteral("gui-work/tags.conf");
    writeFile(conf, "[output]\nformat = flac\ndirectory = gui-work/tagged\n"
                    "naming = %tracknumber%\n"
                    "[metadata]\nproviders = cdtext\n"
                    "[verify]\nmethods = none\n");
    MainWindow w(conf);
    auto *drives = w.findChild<QComboBox *>(QStringLiteral("drives"));
    auto *table = w.findChild<QTableWidget *>(QStringLiteral("tracks"));
    auto *read = w.findChild<QAction *>(QStringLiteral("read"));
    auto *rip = w.findChild<QAction *>(QStringLiteral("rip"));
    auto *tags = w.findChild<QAction *>(QStringLiteral("tags"));
    QVERIFY(tags && !tags->isEnabled()); /* no disc yet */
    QCOMPARE(tags->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_T));
    drives->addItem(QStringLiteral("disc.cue"), image);
    drives->setCurrentIndex(drives->count() - 1);
    read->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(rip->isEnabled(), 20000);
    QVERIFY(tags->isEnabled());

    /* The page's rows: KEY=value, in order. */
    auto rows = [](QTableWidget *t) {
        QStringList out;
        for (int r = 0; r < t->rowCount(); r++)
            out << t->item(r, 0)->text() + QLatin1Char('=') +
                       t->item(r, 1)->text();
        return out;
    };
    auto setRow = [](QTableWidget *t, const QString &key,
                     const QString &value) {
        for (int r = 0; r < t->rowCount(); r++)
            if (t->item(r, 0)->text() == key) {
                t->item(r, 1)->setText(value);
                return;
            }
        int r = t->rowCount();
        t->insertRow(r);
        t->setItem(r, 0, new QTableWidgetItem(key));
        t->setItem(r, 1, new QTableWidgetItem(value));
    };
    auto inDialog = [](const std::function<void(TagDialog *)> &f) {
        QTimer::singleShot(0, qApp, [f] {
            auto *d =
                qobject_cast<TagDialog *>(QApplication::activeModalWidget());
            QVERIFY(d);
            f(d);
        });
    };

    bool done = false;
    inDialog([&](TagDialog *d) {
        auto *page = d->findChild<QComboBox *>(QStringLiteral("tagPage"));
        auto *t = d->findChild<QTableWidget *>(QStringLiteral("tagTable"));
        auto *problem = d->findChild<QLabel *>(QStringLiteral("tagProblem"));
        auto *ok =
            d->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok);
        /* The album and the three tracks; the album's first. */
        QCOMPARE(page->count(), 4);
        QCOMPARE(page->currentIndex(), 0);
        /* Known by their names, the keys themselves in the tool tips; one
         * typed by its name is its key. */
        QCOMPARE(t->item(0, 0)->text(), QStringLiteral("ALBUM"));
        QCOMPARE(t->item(0, 0)->toolTip(), QStringLiteral("ALBUM"));
        {
            auto *model = t->model();
            QStyleOptionViewItem option;
            const QModelIndex at = model->index(0, 0);
            std::unique_ptr<QWidget> editor(
                t->itemDelegate()->createEditor(t, option, at));
            auto *edit = qobject_cast<QLineEdit *>(editor.get());
            QVERIFY(edit);
            t->itemDelegate()->setEditorData(edit, at);
            QCOMPARE(edit->text(), QStringLiteral("Album"));
            edit->setText(QStringLiteral("catalogue number"));
            t->itemDelegate()->setModelData(edit, model, at);
            QCOMPARE(t->item(0, 0)->text(), QStringLiteral("CATALOGNUMBER"));
            edit->setText(QStringLiteral("Album"));
            t->itemDelegate()->setModelData(edit, model, at);
        }
        QVERIFY2(rows(t).contains(QStringLiteral("ALBUM=Noise Café")),
                 qPrintable(rows(t).join(QLatin1Char('\n'))));
        setRow(t, QStringLiteral("LABEL"), QStringLiteral("Test Label"));
        setRow(t, QStringLiteral("GENRE"), QStringLiteral("nonsense"));
        /* Track 1: its songwriter, from the CD-Text, taken out. */
        page->setCurrentIndex(1);
        QVERIFY2(rows(t).contains(QStringLiteral("WRITER=W. Riter")),
                 qPrintable(rows(t).join(QLatin1Char('\n'))));
        setRow(t, QStringLiteral("TITLE"), QStringLiteral("Dialog One"));
        setRow(t, QStringLiteral("WRITER"), QString());
        page->setCurrentIndex(2);
        setRow(t, QStringLiteral("comment"), QStringLiteral("hello"));
        /* A genre MusicBrainz would not take: not accepted, and where. */
        ok->click();
        QVERIFY(d->isVisible());
        QVERIFY(!problem->isHidden());
        QVERIFY(problem->text().startsWith(QStringLiteral("GENRE")));
        QCOMPARE(page->currentIndex(), 0);
        setRow(t, QStringLiteral("GENRE"), QStringLiteral("jazz"));
        ok->click();
        done = true;
    });
    tags->trigger();
    QVERIFY(done);
    /* The fields' own tags in the fields. */
    QCOMPARE(table->item(0, 3)->text(), QStringLiteral("Dialog One"));
    QCOMPARE(w.findChild<QLineEdit *>(QStringLiteral("genre"))->text(),
             QStringLiteral("jazz"));

    /* Again: as left, track 2's shown from the list's menu would be. */
    done = false;
    inDialog([&](TagDialog *d) {
        auto *page = d->findChild<QComboBox *>(QStringLiteral("tagPage"));
        auto *t = d->findChild<QTableWidget *>(QStringLiteral("tagTable"));
        QVERIFY(rows(t).contains(QStringLiteral("LABEL=Test Label")));
        page->setCurrentIndex(1);
        QVERIFY(rows(t).contains(QStringLiteral("TITLE=Dialog One")));
        QVERIFY(!rows(t)
                     .join(QLatin1Char('\n'))
                     .contains(QStringLiteral("WRITER")));
        page->setCurrentIndex(2);
        QVERIFY(rows(t).contains(QStringLiteral("COMMENT=hello")));
        d->reject();
        done = true;
    });
    tags->trigger();
    QVERIFY(done);

    rip->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(read->isEnabled(), 30000);
    QByteArray one = readFile(QStringLiteral("gui-work/tagged/01.flac"));
    QByteArray two = readFile(QStringLiteral("gui-work/tagged/02.flac"));
    QVERIFY(one.contains("TITLE=Dialog One"));
    QVERIFY(one.contains("LABEL=Test Label") &&
            two.contains("LABEL=Test Label"));
    QVERIFY(one.contains("GENRE=jazz"));
    QVERIFY(!one.contains("WRITER="));
    QVERIFY(two.contains("COMMENT=hello") && !one.contains("COMMENT=hello"));
}

/* No output directory in the settings: Rip asks for one, nothing ripped
 * if none is chosen; chosen, it is saved in the settings and the rip goes
 * there.  Test writes nothing, and asks nothing. */
void TestGui::askRipDirectory()
{
    QString chosen = QDir(QStringLiteral("gui-work/asked")).absolutePath();
    QDir(chosen).removeRecursively();
    QDir().mkpath(chosen);
    QString conf = QStringLiteral("gui-work/ask.conf");
    writeFile(conf, "[output]\nformat = pcm\nnaming = %tracknumber%\n"
                    "[metadata]\nproviders = cdtext\n"
                    "[verify]\nmethods = none\n");
    MainWindow w(conf);
    auto *drives = w.findChild<QComboBox *>(QStringLiteral("drives"));
    auto *read = w.findChild<QAction *>(QStringLiteral("read"));
    auto *rip = w.findChild<QAction *>(QStringLiteral("rip"));
    auto *test = w.findChild<QAction *>(QStringLiteral("test"));
    auto *where = w.findChild<QLabel *>(QStringLiteral("destination"));
    QVERIFY(where->text().contains(QStringLiteral("nowhere")));
    drives->addItem(QStringLiteral("disc.cue"), image);
    drives->setCurrentIndex(drives->count() - 1);
    read->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(rip->isEnabled(), 20000);

    /* The chooser, answered as it opens: no, then this folder. */
    int asked = 0;
    auto answer = [&asked](const QString &dir) {
        QTimer::singleShot(0, qApp, [&asked, dir] {
            auto *d =
                qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
            QVERIFY(d);
            QCOMPARE(d->objectName(), QStringLiteral("ripDirectoryDialog"));
            asked++;
            if (dir.isEmpty()) {
                d->reject();
                return;
            }
            d->setDirectory(dir);
            d->selectFile(dir);
            static_cast<QDialog *>(d)->accept();
        });
    };

    /* Test writes nothing: no question. */
    test->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(test->isEnabled(), 60000);
    QCOMPARE(asked, 0);

    answer(QString());
    rip->trigger();
    QCOMPARE(asked, 1);
    QVERIFY(rip->isEnabled()); /* not started */
    QVERIFY(w.statusBar()->currentMessage().contains(
        QStringLiteral("choose where rips go")));
    QVERIFY(!readFile(conf).contains("directory"));

    answer(chosen);
    rip->trigger();
    QCOMPARE(asked, 2);
    QTRY_VERIFY_WITH_TIMEOUT(read->isEnabled(), 30000);
    QVERIFY(QFile::exists(chosen + QStringLiteral("/01.pcm")));
    QVERIFY2(readFile(conf).contains("directory = " + chosen.toUtf8()),
             readFile(conf).constData());
    QVERIFY(where->toolTip().contains(QDir::toNativeSeparators(chosen)));

    /* Asked once: the next rip, the disc read again, goes there too. */
    QDir(chosen).removeRecursively();
    read->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(rip->isEnabled(), 20000);
    rip->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(read->isEnabled(), 30000);
    QCOMPARE(asked, 2);
    QVERIFY(QFile::exists(chosen + QStringLiteral("/01.pcm")));
}

/* An Enhanced CD's data track, kept as an ISO when the settings say so. */
void TestGui::dataTrack()
{
    QString dir = QFileInfo(image).absolutePath();
    for (bool keep : {false, true}) {
        QString conf = QStringLiteral("gui-work/data.conf");
        writeFile(conf, QByteArray("[output]\nformat = pcm\n"
                                   "directory = gui-work/data\n"
                                   "naming = %tracknumber%\n"
                                   "data-tracks = ") +
                            (keep ? "iso" : "none") +
                            "\n[metadata]\nproviders = none\n"
                            "[verify]\nmethods = none\n");
        MainWindow w(conf);
        auto *drives = w.findChild<QComboBox *>(QStringLiteral("drives"));
        auto *table = w.findChild<QTableWidget *>(QStringLiteral("tracks"));
        auto *read = w.findChild<QAction *>(QStringLiteral("read"));
        auto *rip = w.findChild<QAction *>(QStringLiteral("rip"));
        drives->addItem(QStringLiteral("enhanced.cue"),
                        dir + QStringLiteral("/enhanced.cue"));
        drives->setCurrentIndex(drives->count() - 1);
        read->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(rip->isEnabled(), 20000);
        QCOMPARE(table->rowCount(), 4);
        QCOMPARE(table->item(3, 3)->text(), QStringLiteral("(data)"));
        QCOMPARE(bool(table->item(3, 0)->flags() & Qt::ItemIsUserCheckable),
                 keep);
        if (!keep)
            continue;
        QCOMPARE(table->item(3, 0)->checkState(), Qt::Checked);
        rip->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(read->isEnabled(), 30000);
        QCOMPARE(table->item(3, 6)->text(),
                 QStringLiteral("Kept as an ISO, 298 sectors (run-out left "
                                "out)"));
        /* Named by the disc's ID, no database knowing it. */
        QCOMPARE(QFileInfo(QStringLiteral(
                               "gui-work/data/Unknown Artist - Unknown Album "
                               "[KG.NY06lnFMeS7Ks1mw0UPzgJX4-] - Track 04.iso"))
                     .size(),
                 qint64(298) * 2048);
    }
}

/* window.ini, beside the settings read: the window's size and the disc
 * image last chosen come back; none with --no-config.  Shortcuts, and no
 * tray to eject in an image. */
void TestGui::windowState()
{
    QDir().mkpath(QStringLiteral("gui-work/state"));
    QString conf = QStringLiteral("gui-work/state/madrip.conf");
    QString ini = QStringLiteral("gui-work/state/window.ini");
    QFile::remove(ini);
    writeFile(conf, "[metadata]\nproviders = none\n");
    QString disc =
        QFileInfo(image).absolutePath() + QStringLiteral("/enhanced.cue");
    {
        MainWindow w(conf);
        auto *drives = w.findChild<QComboBox *>(QStringLiteral("drives"));
        auto *eject = w.findChild<QAction *>(QStringLiteral("eject"));
        drives->addItem(QStringLiteral("enhanced.cue"), disc);
        drives->setCurrentIndex(drives->count() - 1);
        QVERIFY(eject && !eject->isEnabled()); /* an image */
        QVERIFY(w.findChild<QAction *>(QStringLiteral("read"))
                    ->shortcuts()
                    .contains(QKeySequence(Qt::CTRL | Qt::Key_R)));
        QCOMPARE(w.findChild<QAction *>(QStringLiteral("open"))->shortcut(),
                 QKeySequence(QKeySequence::Open));
        QVERIFY(w.findChild<QAction *>(QStringLiteral("quit")));
        w.show();
        /* No narrower than its tool bar, which depends on the fonts. */
        const int width = qMax(700, w.minimumWidth());
        w.resize(width, 520);
        QTRY_COMPARE(w.size(), QSize(width, 520));
        /* The track list's columns are resized by dragging: Title (3),
         * Artist, Length; the tick, play button and number are not. */
        QHeaderView *h = w.findChild<QTableWidget *>()->horizontalHeader();
        for (int c : {3, 4, 5})
            QCOMPARE(h->sectionResizeMode(c), QHeaderView::Interactive);
        QCOMPARE(h->sectionResizeMode(0), QHeaderView::ResizeToContents);
        QVERIFY(h->stretchLastSection());
        h->resizeSection(3, 157);
        w.close();
    }
    QVERIFY(QFile::exists(ini));
    {
        MainWindow w(conf);
        auto *drives = w.findChild<QComboBox *>(QStringLiteral("drives"));
        QCOMPARE(drives->currentData().toString(), disc);
        w.show();
        QTRY_COMPARE(w.size(), QSize(qMax(700, w.minimumWidth()), 520));
        /* As dragged, and still resizable. */
        QHeaderView *h = w.findChild<QTableWidget *>()->horizontalHeader();
        QCOMPARE(h->sectionSize(3), 157);
        QCOMPARE(h->sectionResizeMode(3), QHeaderView::Interactive);
        w.close();
    }
    /* --no-config: nothing read, nothing written. */
    QFile::remove(ini);
    {
        MainWindow w(QString(), true);
        /* "~/" the home directory, as the command line takes it. */
        madrip_error herr;
        madrip_ctx *hctx = madrip_ctx_new(&herr);
        QVERIFY2(hctx, herr.message);
        madrip_config *over = madrip_config_new(&herr);
        QVERIFY2(over, herr.message);
        QCOMPARE(
            madrip_config_set(over, "output", "directory", "~/Rips", &herr),
            MADRIP_OK);
        madrip_settings_options so;
        madrip_settings_options_init(&so);
        so.no_file = true;
        so.overrides = over;
        madrip_settings *home = madrip_settings_new(hctx, &so, &herr);
        madrip_config_free(over);
        QVERIFY2(home, herr.message);
        QCOMPARE(RipWorker::ripDirectory(home),
                 QDir::homePath() + QStringLiteral("/Rips"));
        madrip_settings_free(home);
        madrip_ctx_free(hctx);
        /* No directory set: none, asked for when a rip needs one. */
        auto *where = w.findChild<QLabel *>(QStringLiteral("destination"));
        QVERIFY(where && where->text().contains(QStringLiteral("nowhere")));
        QVERIFY(where->toolTip().startsWith(QStringLiteral("Asked")));
        w.show();
        w.close();
    }
    QVERIFY(!QFile::exists(ini));
}

/* The chosen release's cover, from with_servers.py's fake MusicBrainz and
 * Cover Art Archive: none for no release, and back when chosen again. */
void TestGui::coverPreview()
{
    QByteArray server = qgetenv("MADRIP_TEST_SERVER");
    if (server.isEmpty())
        QSKIP("no test server (run by with_servers.py)");
    QString conf = QStringLiteral("gui-work/cover.conf");
    writeFile(conf, "[metadata]\nproviders = musicbrainz\n"
                    "[metadata.musicbrainz]\nserver = " +
                        server +
                        "/exact\ninterval = 0\n"
                        "[cover]\nserver = " +
                        server +
                        "/caa\n"
                        "[verify]\nmethods = none\n");
    MainWindow w(conf);
    auto *drives = w.findChild<QComboBox *>(QStringLiteral("drives"));
    auto *release = w.findChild<QComboBox *>(QStringLiteral("release"));
    auto *cover = w.findChild<QLabel *>(QStringLiteral("cover"));
    auto *rip = w.findChild<QAction *>(QStringLiteral("rip"));
    QVERIFY(cover);
    drives->addItem(QStringLiteral("disc.cue"), image);
    drives->setCurrentIndex(drives->count() - 1);
    w.findChild<QAction *>(QStringLiteral("read"))->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(rip->isEnabled(), 20000);
    QVERIFY(release->currentIndex() > 0); /* found by its disc ID */
    /* MusicBrainz knows it: nothing to add. */
    QVERIFY(w.findChild<QToolButton *>(QStringLiteral("addToMusicBrainz"))
                ->isHidden());
    QTRY_VERIFY_WITH_TIMEOUT(!cover->isHidden(), 10000);
    QVERIFY(!cover->pixmap().isNull());
    release->setCurrentIndex(0); /* no release: no cover */
    QTRY_VERIFY_WITH_TIMEOUT(cover->isHidden(), 10000);
    release->setCurrentIndex(1);
    QTRY_VERIFY_WITH_TIMEOUT(!cover->isHidden(), 10000);
}

/* A disc its ID does not find, searched for by artist and title in
 * with_servers.py's fake MusicBrainz: the releases found are listed, and
 * the first is chosen. */
void TestGui::searchRelease()
{
    QByteArray server = qgetenv("MADRIP_TEST_SERVER");
    if (server.isEmpty())
        QSKIP("no test server (run by with_servers.py)");
    QString conf = QStringLiteral("gui-work/search.conf");
    writeFile(conf, "[metadata]\nproviders = musicbrainz\n"
                    "[metadata.musicbrainz]\nserver = " +
                        server +
                        "/search\ninterval = 0\n"
                        "[cover]\nenabled = false\n"
                        "[verify]\nmethods = none\n");
    MainWindow w(conf);
    auto *drives = w.findChild<QComboBox *>(QStringLiteral("drives"));
    auto *release = w.findChild<QComboBox *>(QStringLiteral("release"));
    auto *table = w.findChild<QTableWidget *>(QStringLiteral("tracks"));
    auto *search = w.findChild<QToolButton *>(QStringLiteral("search"));
    auto *rip = w.findChild<QAction *>(QStringLiteral("rip"));
    QVERIFY(search && !search->isEnabled()); /* no disc read yet */
    drives->addItem(QStringLiteral("disc.cue"), image);
    drives->setCurrentIndex(drives->count() - 1);
    w.findChild<QAction *>(QStringLiteral("read"))->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(rip->isEnabled(), 20000);
    QCOMPARE(release->count(), 1); /* none: the disc ID is unknown */
    QVERIFY(search->isEnabled());
    /* MusicBrainz's page adding it is offered (not opened here). */
    auto *add = w.findChild<QToolButton *>(QStringLiteral("addToMusicBrainz"));
    QVERIFY(add && !add->isHidden());
    QVERIFY(QMetaObject::invokeMethod(
        &w, "startSearch", Q_ARG(QString, QStringLiteral("The Testers")),
        Q_ARG(QString, QStringLiteral("Noise Café"))));
    QTRY_COMPARE_WITH_TIMEOUT(release->count(), 3, 20000);
    QTRY_VERIFY_WITH_TIMEOUT(rip->isEnabled(), 20000);
    QCOMPARE(release->currentIndex(), 1);
    QVERIFY(release->currentText().contains(QStringLiteral(", search")));
    QCOMPARE(table->item(0, 3)->text(), QStringLiteral("First Track"));
}

/* The releases side by side: found by what is on the case, however it is
 * typed; none is a choice too. */
void TestGui::chooseRelease()
{
    auto release = [](const char *provider, const char *description,
                      const char *country, const char *number,
                      const char *barcode, bool exact) {
        ReleaseInfo r;
        r.provider = QString::fromLatin1(provider);
        r.description = QString::fromLatin1(description);
        r.artist = QStringLiteral("The Testers");
        r.album = QStringLiteral("Noise");
        r.date = QStringLiteral("1996-05-21");
        r.exact = exact;
        r.albumTags = {
            {QStringLiteral("RELEASECOUNTRY"), QString::fromLatin1(country)},
            {QStringLiteral("CATALOGNUMBER"), QString::fromLatin1(number)},
            {QStringLiteral("BARCODE"), QString::fromLatin1(barcode)},
            {QStringLiteral("DISCNUMBER"), QStringLiteral("1")},
            {QStringLiteral("DISCTOTAL"), QStringLiteral("2")}};
        return r;
    };
    const QVector<ReleaseInfo> releases = {
        release("musicbrainz", "one", "US", "31454 0526 2", "731454052627",
                true),
        release("ctdb", "Discogs 3907238: two", "XE", "540 526-2",
                "731454068321", true),
        release("ctdb", "freedb: three", "", "", "", false)};
    ReleaseDialog d(releases, 0, QStringLiteral("Which?"),
                    QStringLiteral("Choose"), QStringLiteral("Cancel"),
                    nullptr);
    auto *list = d.findChild<QTreeWidget *>(QStringLiteral("releases"));
    auto *filter = d.findChild<QLineEdit *>(QStringLiteral("releaseFilter"));
    auto *none = d.findChild<QCheckBox *>(QStringLiteral("noRelease"));
    QVERIFY(list && filter && none);
    QCOMPARE(list->topLevelItemCount(), 3);
    QCOMPARE(d.release(), 0);
    QCOMPARE(list->topLevelItem(1)->text(7), QStringLiteral("Discogs 3907238"));
    QCOMPARE(list->topLevelItem(0)->text(6), QStringLiteral("1 of 2"));
    QCOMPARE(list->topLevelItem(2)->text(8), QStringLiteral("Close"));

    auto shown = [list] {
        QString s;
        for (int i = 0; i < list->topLevelItemCount(); i++)
            s += list->topLevelItem(i)->isHidden() ? QLatin1Char('-')
                                                   : QLatin1Char('x');
        return s;
    };
    for (auto [typed, want] :
         {std::pair{"7 31454 05262 7", "x--"}, /* as a barcode is printed */
          std::pair{"0731454068321", "-x-"},   /* as an EAN */
          std::pair{"540526", "xx-"}, /* in 31454 0526 2 as well */
          std::pair{"540 526-2 xe", "-x-"}, std::pair{"discogs xe", "-x-"},
          std::pair{"testers", "xxx"}, std::pair{"nothing such", "---"},
          std::pair{"", "xxx"}}) {
        filter->setText(QString::fromLatin1(typed));
        QCOMPARE(shown(), QString::fromLatin1(want));
    }
    /* Hidden by the filter, it was chosen no more. */
    QCOMPARE(d.release(), -1);
    list->setCurrentItem(list->topLevelItem(1));
    QCOMPARE(d.release(), 1);
    /* Sorted, the release is still the same one. */
    list->sortItems(2, Qt::DescendingOrder);
    QCOMPARE(d.release(), 1);
    none->setChecked(true);
    QCOMPARE(d.release(), -1);
    list->setCurrentItem(list->topLevelItem(0));
    QVERIFY(!none->isChecked());
}

/* [gui] language: the window in Greek, from its resources, plural forms
 * included; English for en, and for a language with no translation. */
void TestGui::language()
{
    QString conf = QStringLiteral("gui-work/language.conf");
    writeFile(conf, "[gui]\nlanguage = el\n");
    QCOMPARE(configuredLanguage(conf, false), QStringLiteral("el"));
    QCOMPARE(configuredLanguage(conf, true), QStringLiteral("auto"));
#ifdef MADRIP_GUI_TRANSLATIONS
    /* The tests after this one read English, even if this one fails. */
    auto english =
        qScopeGuard([] { installTranslations(QStringLiteral("en")); });
    QCOMPARE(installTranslations(QStringLiteral("el")).language(),
             QLocale::Greek);
    /* The libraries' messages, gettext's, in the window's language. */
    QCOMPARE(qgetenv("LANGUAGE"), QByteArray("el_GR"));
    {
        MainWindow w(conf);
        QCOMPARE(w.findChild<QAction *>(QStringLiteral("rip"))->text(),
                 QStringLiteral("Αντιγραφή"));
        QCOMPARE(QCoreApplication::translate("RipWorker", "%n sectors skipped",
                                             nullptr, 1),
                 QStringLiteral("1 τομέας παραλείφθηκε"));
        QCOMPARE(QCoreApplication::translate("RipWorker", "%n sectors skipped",
                                             nullptr, 3),
                 QStringLiteral("3 τομείς παραλείφθηκαν"));
    }
    /* Qt's own buttons too, which Qt has no Greek for, and no page of
     * Settings cut off at the side by longer words. */
    {
        madrip_ctx *ctx = madrip_ctx_new(nullptr);
        QVERIFY(ctx);
        auto freed = qScopeGuard([ctx] { madrip_ctx_free(ctx); });
        SettingsDialog d(ctx, conf, conf);
        auto *buttons = d.findChild<QDialogButtonBox *>();
        QVERIFY(buttons);
        QCOMPARE(buttons->button(QDialogButtonBox::Cancel)
                     ->text()
                     .remove(QLatin1Char('&')),
                 QStringLiteral("Άκυρο"));
        d.show();
        auto *list = d.findChild<QListWidget *>(QStringLiteral("pageList"));
        QVERIFY(list);
        int checked = 0;
        for (int i = 0; i < list->count(); i++) {
            list->setCurrentRow(i);
            QCoreApplication::processEvents();
            const auto areas = d.findChildren<QScrollArea *>();
            for (QScrollArea *area : areas) {
                if (!area->isVisible())
                    continue;
                int needs = area->widget()->minimumSizeHint().width();
                QTRY_VERIFY2(area->viewport()->width() >= needs,
                             qPrintable(QStringLiteral("%1: %2 of %3 pixels")
                                            .arg(list->item(i)->text())
                                            .arg(area->viewport()->width())
                                            .arg(needs)));
                checked += needs > 200;
            }
        }
        QVERIFY(checked >= 5);
    }
#endif
    QCOMPARE(installTranslations(QStringLiteral("xx")).language(), QLocale::C);
    QCOMPARE(qgetenv("LANGUAGE"), QByteArray("en")); /* as the window: none */
    QCOMPARE(installTranslations(QStringLiteral("en")).language(), QLocale::C);
    QCOMPARE(qgetenv("LANGUAGE"), QByteArray("en"));
    MainWindow w(conf);
    QCOMPARE(w.findChild<QAction *>(QStringLiteral("rip"))->text(),
             QStringLiteral("Rip"));
}

void TestGui::bulkRip()
{
    QString conf = QStringLiteral("gui-work/bulk.conf");
    writeFile(conf, "[output]\n"
                    "format = pcm\n"
                    "directory = gui-work/bulk\n"
                    "naming = %tracknumber%\n"
                    "[metadata]\n"
                    "providers = cdtext\n"
                    "[verify]\n"
                    "methods = none\n");
    MainWindow w(conf);
    w.show();
    auto *drives = w.findChild<QComboBox *>(QStringLiteral("drives"));
    auto *release = w.findChild<QComboBox *>(QStringLiteral("release"));
    auto *read = w.findChild<QAction *>(QStringLiteral("read"));
    auto *rip = w.findChild<QAction *>(QStringLiteral("rip"));
    auto *bulk = w.findChild<QAction *>(QStringLiteral("bulk"));
    auto *log = w.findChild<QPlainTextEdit *>(QStringLiteral("log"));
    QVERIFY(drives && release && read && rip && bulk && log);
    drives->addItem(QStringLiteral("disc.cue"), image);
    drives->setCurrentIndex(drives->count() - 1);
    read->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(rip->isEnabled(), 20000);

    /* No release chosen, one found: Bulk Rip asks which, the disc read
     * now ripped first. */
    QCOMPARE(release->count(), 2);
    release->setCurrentIndex(0);
    bool started = false, asked = false;
    whenAsked(QStringLiteral("bulkDialog"), [&started](QDialog *d) {
        auto *now = d->findChild<QCheckBox *>(QStringLiteral("bulkNow"));
        auto *eject = d->findChild<QCheckBox *>(QStringLiteral("bulkEject"));
        started = now && now->isChecked() && eject && eject->isChecked();
        d->accept();
    });
    whenAsked(QStringLiteral("releaseDialog"), [&asked](QDialog *d) {
        auto *list = d->findChild<QTreeWidget *>(QStringLiteral("releases"));
        auto *none = d->findChild<QCheckBox *>(QStringLiteral("noRelease"));
        asked =
            list && none && list->topLevelItemCount() == 1 && none->isChecked();
        if (asked) {
            list->setCurrentItem(list->topLevelItem(0));
            asked = !none->isChecked();
        }
        d->accept();
    });
    bulk->trigger();
    QVERIFY(started);
    QVERIFY(w.bulk());
    QVERIFY2(w.windowTitle().endsWith(QStringLiteral("madrip (Bulk Rip)")),
             qPrintable(w.windowTitle()));
    QTRY_VERIFY_WITH_TIMEOUT(asked, 20000);
    auto *status = w.findChild<QLabel *>(QStringLiteral("bulkStatus"));
    QVERIFY(status);
    QTRY_COMPARE_WITH_TIMEOUT(status->text(),
                              QStringLiteral("Bulk Rip: 1 ripped"), 30000);
    QCOMPARE(release->currentIndex(), 1);
    for (const char *f : {"01.pcm", "02.pcm", "03.pcm"})
        QVERIFY(QFileInfo::exists(QStringLiteral("gui-work/bulk/") +
                                  QLatin1String(f)));
    /* An image's: no tray to open. */
    QVERIFY(!log->toPlainText().contains(QStringLiteral("Ejecting")));
    QVERIFY(read->isEnabled());

    /* The same disc read again: its files are there, so it is not ripped,
     * and Bulk Rip goes on; the release, by disc ID, not asked. */
    read->trigger();
    QTRY_COMPARE_WITH_TIMEOUT(
        status->text(), QStringLiteral("Bulk Rip: 1 ripped, 1 not"), 30000);
    QVERIFY2(log->toPlainText().contains(QStringLiteral("is there already")),
             qPrintable(log->toPlainText()));
    QVERIFY(w.bulk());

    /* Ended: the menu says Bulk Rip again, and a disc read is left be. */
    bulk->trigger();
    QVERIFY(!w.bulk());
    QVERIFY(!status->isVisible());
    QCOMPARE(w.windowTitle(), QStringLiteral("madrip"));
    QVERIFY(bulk->text().startsWith(QStringLiteral("Bulk Rip")));
    QVERIFY(log->toPlainText().contains(
        QStringLiteral("Bulk Rip ended: 1 ripped, 1 not.")));
    QTRY_VERIFY_WITH_TIMEOUT(read->isEnabled(), 20000);
    read->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(rip->isEnabled(), 20000);
    QTest::qWait(200);
    QVERIFY(rip->isEnabled()); /* not ripping */
}

/* Bulk Rip: a disc skipped at the release question, and one that cannot
 * be read, each counted as not ripped, and Bulk Rip going on. */
void TestGui::bulkSkipAndUnreadable()
{
    QString conf = QStringLiteral("gui-work/bulk2.conf");
    writeFile(conf, "[output]\n"
                    "format = pcm\n"
                    "directory = gui-work/bulk2\n"
                    "naming = %tracknumber%\n"
                    "[metadata]\n"
                    "providers = cdtext\n"
                    "[verify]\n"
                    "methods = none\n");
    QString broken = QStringLiteral("gui-work/broken.cue");
    writeFile(broken, "FILE \"nowhere.bin\" BINARY\n  TRACK 01 AUDIO\n");
    MainWindow w(conf);
    w.show();
    auto *drives = w.findChild<QComboBox *>(QStringLiteral("drives"));
    auto *release = w.findChild<QComboBox *>(QStringLiteral("release"));
    auto *read = w.findChild<QAction *>(QStringLiteral("read"));
    auto *rip = w.findChild<QAction *>(QStringLiteral("rip"));
    auto *log = w.findChild<QPlainTextEdit *>(QStringLiteral("log"));
    QVERIFY(drives && release && read && rip && log);
    drives->addItem(QStringLiteral("disc.cue"), image);
    drives->setCurrentIndex(drives->count() - 1);
    read->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(rip->isEnabled(), 20000);

    /* Skipped: no release, as asked. */
    release->setCurrentIndex(0);
    bool asked = false;
    whenAsked(QStringLiteral("releaseDialog"), [&asked](QDialog *d) {
        asked = true;
        d->reject();
    });
    w.startBulk(true, true);
    QVERIFY(asked);
    auto *status = w.findChild<QLabel *>(QStringLiteral("bulkStatus"));
    QVERIFY(status);
    QCOMPARE(status->text(), QStringLiteral("Bulk Rip: 0 ripped, 1 not"));
    QVERIFY(log->toPlainText().contains(
        QStringLiteral("Bulk Rip: the disc was skipped.")));
    QVERIFY(!QFileInfo::exists(QStringLiteral("gui-work/bulk2/01.pcm")));

    /* A disc that cannot be read: counted, and Bulk Rip goes on. */
    drives->addItem(QStringLiteral("broken.cue"), broken);
    drives->setCurrentIndex(drives->count() - 1);
    QTRY_VERIFY_WITH_TIMEOUT(read->isEnabled(), 20000);
    read->trigger();
    QTRY_COMPARE_WITH_TIMEOUT(
        status->text(), QStringLiteral("Bulk Rip: 0 ripped, 2 not"), 20000);
    QVERIFY(log->toPlainText().contains(
        QStringLiteral("Bulk Rip: the disc could not be read.")));
    QVERIFY(w.bulk());
    w.endBulk();
}

/* A rip whose files are there: asked whether to write over them.  No
 * leaves Rip to try again, the session kept; yes rips over them, the
 * tags typed over kept. */
void TestGui::replaceFiles()
{
    QString conf = QStringLiteral("gui-work/replace.conf");
    writeFile(conf, "[output]\n"
                    "format = pcm\n"
                    "directory = gui-work/replace\n"
                    "naming = %tracknumber%\n"
                    "after = echo after-ran\n"
                    "[metadata]\n"
                    "providers = cdtext\n"
                    "[verify]\n"
                    "methods = none\n");
    MainWindow w(conf);
    w.show();
    auto *drives = w.findChild<QComboBox *>(QStringLiteral("drives"));
    auto *read = w.findChild<QAction *>(QStringLiteral("read"));
    auto *rip = w.findChild<QAction *>(QStringLiteral("rip"));
    auto *log = w.findChild<QPlainTextEdit *>(QStringLiteral("log"));
    auto *album = w.findChild<QLineEdit *>(QStringLiteral("album"));
    QVERIFY(drives && read && rip && log && album);
    drives->addItem(QStringLiteral("disc.cue"), image);
    drives->setCurrentIndex(drives->count() - 1);
    read->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(rip->isEnabled(), 20000);
    rip->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(read->isEnabled(), 30000);
    QVERIFY(QFileInfo::exists(QStringLiteral("gui-work/replace/01.pcm")));
    /* [output] after: run once the rip is done, its output in the log. */
    QTRY_VERIFY_WITH_TIMEOUT(
        log->toPlainText().contains(QStringLiteral("echo after-ran: done.")),
        20000);
    /* "Running echo after-ran", its output, and "...: done." */
    QCOMPARE(log->toPlainText().count(QStringLiteral("after-ran")), 3);

    read->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(rip->isEnabled(), 20000);
    album->setText(QStringLiteral("Typed Over"));
    bool asked = false;
    whenAsked(QStringLiteral("replaceDialog"), [&asked](QDialog *d) {
        asked = true;
        static_cast<QMessageBox *>(d)->button(QMessageBox::Cancel)->click();
    });
    rip->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(asked, 20000);
    QTRY_VERIFY_WITH_TIMEOUT(rip->isEnabled(), 20000);
    /* As asked: no error. */
    QVERIFY(log->toPlainText().contains(QStringLiteral("Not ripped: ")));
    QVERIFY(!log->toPlainText().contains(QStringLiteral("Error:")));
    QCOMPARE(album->text(), QStringLiteral("Typed Over"));

    asked = false;
    whenAsked(QStringLiteral("replaceDialog"), [&asked](QDialog *d) {
        asked = true;
        d->findChild<QPushButton *>(QStringLiteral("overwrite"))->click();
    });
    rip->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(asked, 20000);
    QTRY_VERIFY_WITH_TIMEOUT(
        w.statusBar()->currentMessage().startsWith(QStringLiteral("Done")),
        30000);
    QVERIFY(log->toPlainText().contains(
        QStringLiteral("Writing over the files there already.")));
    /* The log named with the album typed over. */
    QCOMPARE(QDir(QStringLiteral("gui-work/replace"))
                 .entryList({QStringLiteral("* - Typed Over.log")})
                 .size(),
             1);

    /* Gone on with: no database asked here, so nothing kept, all ripped
     * again. */
    read->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(rip->isEnabled(), 20000);
    asked = false;
    whenAsked(QStringLiteral("replaceDialog"), [&asked](QDialog *d) {
        asked = true;
        d->findChild<QPushButton *>(QStringLiteral("resume"))->click();
    });
    rip->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(asked, 20000);
    QTRY_VERIFY_WITH_TIMEOUT(
        log->toPlainText().contains(QStringLiteral("Going on with the rip")),
        20000);
    QTRY_VERIFY_WITH_TIMEOUT(
        w.statusBar()->currentMessage().startsWith(QStringLiteral("Done")),
        30000);
    QVERIFY(!log->toPlainText().contains(QStringLiteral("kept from the rip")));
}

/* Bulk Rip refuses a disc whose files are there; ended, the same disc
 * read and ripped by hand asks whether to write over them. */
void TestGui::replaceAfterBulk()
{
    QString conf = QStringLiteral("gui-work/replace2.conf");
    writeFile(conf, "[output]\n"
                    "format = pcm\n"
                    "directory = gui-work/replace2\n"
                    "naming = %tracknumber%\n"
                    "[metadata]\n"
                    "providers = cdtext\n"
                    "[verify]\n"
                    "methods = none\n");
    MainWindow w(conf);
    w.show();
    auto *drives = w.findChild<QComboBox *>(QStringLiteral("drives"));
    auto *read = w.findChild<QAction *>(QStringLiteral("read"));
    auto *rip = w.findChild<QAction *>(QStringLiteral("rip"));
    auto *bulk = w.findChild<QAction *>(QStringLiteral("bulk"));
    QVERIFY(drives && read && rip && bulk);
    drives->addItem(QStringLiteral("disc.cue"), image);
    drives->setCurrentIndex(drives->count() - 1);
    read->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(rip->isEnabled(), 20000);
    rip->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(read->isEnabled(), 30000);

    read->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(rip->isEnabled(), 20000);
    w.startBulk(true, true);
    auto *status = w.findChild<QLabel *>(QStringLiteral("bulkStatus"));
    QTRY_COMPARE_WITH_TIMEOUT(
        status->text(), QStringLiteral("Bulk Rip: 0 ripped, 1 not"), 20000);
    bulk->trigger(); /* End Bulk Rip */
    QVERIFY(!w.bulk());

    QTRY_VERIFY_WITH_TIMEOUT(read->isEnabled(), 20000);
    read->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(rip->isEnabled(), 20000);
    bool asked = false;
    whenAsked(QStringLiteral("replaceDialog"), [&asked](QDialog *d) {
        asked = true;
        static_cast<QMessageBox *>(d)->button(QMessageBox::Cancel)->click();
    });
    rip->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(asked, 20000);
}

/* Settings, Drive: the chosen drive's own read offset, [drive.MODEL]
 * offset, shown, changed and taken out, the rest of the file kept; Find
 * saying why it found none (a drive that is not there: no drive read). */
void TestGui::driveOffsetSetting()
{
    madrip_error err;
    madrip_ctx *ctx = madrip_ctx_new(&err);
    QVERIFY2(ctx, err.message);
    QString conf = QStringLiteral("gui-work/drive-offset.conf");
    writeFile(conf, "# Mine.\n[drive.Optiarc_DVD_RW_AD-7740H]\noffset = 6\n");
    madrip_drive_info info = {"Optiarc", "DVD RW AD-7740H", "A841"};
    const QString id = QStringLiteral("drive.Optiarc_DVD_RW_AD-7740H/offset");
    {
        SettingsDialog d(ctx, conf, conf, nullptr, &info,
                         QStringLiteral("gui-work/no-such-drive"));
        auto *combo = d.findChild<QComboBox *>(id);
        auto *spin = d.findChild<QSpinBox *>(id + QStringLiteral("-number"));
        auto *group = d.findChild<QGroupBox *>(QStringLiteral("thisDrive"));
        QVERIFY(combo && spin && group);
        QVERIFY(group->title().contains(QStringLiteral("Optiarc DVD RW")));
        QCOMPARE(combo->currentIndex(), 1);
        QCOMPARE(spin->value(), 6);
        /* Find: no such drive, so nothing found, and the value stays. */
        auto *find = d.findChild<QPushButton *>(QStringLiteral("findOffset"));
        auto *found = d.findChild<QLabel *>(QStringLiteral("foundOffset"));
        QVERIFY(find && found);
        find->click();
        QTRY_VERIFY_WITH_TIMEOUT(find->isEnabled(), 20000);
        QVERIFY(!found->text().isEmpty());
        QCOMPARE(spin->value(), 6);
        spin->setValue(48);
        /* Its read size: madrip's own, then at most a number, from 8. */
        const QString most =
            QStringLiteral("drive.Optiarc_DVD_RW_AD-7740H/max-read");
        auto *mostCombo = d.findChild<QComboBox *>(most);
        auto *mostSpin =
            d.findChild<QSpinBox *>(most + QStringLiteral("-number"));
        QVERIFY(mostCombo && mostSpin);
        QCOMPARE(mostCombo->currentIndex(), 0);
        QVERIFY(!mostSpin->isEnabled());
        QCOMPARE(mostSpin->value(), MADRIP_DEFAULT_READ_SECTORS);
        QCOMPARE(mostSpin->minimum(), MADRIP_MIN_READ_SECTORS);
        QCOMPARE(mostSpin->maximum(), MADRIP_MAX_READ_SECTORS);
        mostCombo->setCurrentIndex(1);
        QVERIFY(mostSpin->isEnabled());
        mostSpin->setValue(40);
        d.findChild<QDialogButtonBox *>()
            ->button(QDialogButtonBox::Save)
            ->click();
    }
    QCOMPARE(readFile(conf),
             QByteArray("# Mine.\n[drive.Optiarc_DVD_RW_AD-7740H]\n"
                        "offset = 48\nmax-read = 40\n"));
    {
        SettingsDialog d(ctx, conf, conf, nullptr, &info);
        QCOMPARE(d.findChild<QSpinBox *>(
                      QStringLiteral("drive.Optiarc_DVD_RW_AD-7740H/"
                                     "max-read-number"))
                     ->value(),
                 40);
        d.findChild<QComboBox *>(id)->setCurrentIndex(0); /* not set */
        d.findChild<QComboBox *>(QStringLiteral("drive.Optiarc_DVD_RW_AD-7740H/"
                                                "max-read"))
            ->setCurrentIndex(0); /* madrip's own */
        d.findChild<QDialogButtonBox *>()
            ->button(QDialogButtonBox::Save)
            ->click();
    }
    QVERIFY(!readFile(conf).contains("offset"));
    QVERIFY(!readFile(conf).contains("max-read"));
    {
        /* No drive given (a disc image chosen): no row. */
        SettingsDialog d(ctx, conf, conf);
        QVERIFY(!d.findChild<QGroupBox *>(QStringLiteral("thisDrive")));
    }
    madrip_ctx_free(ctx);
}

/* The Commands page: the file's [command.NAME] shown, edited, renamed,
 * added and removed; saved so that madrip reads the file. */
void TestGui::commandsTab()
{
    madrip_error err;
    madrip_ctx *ctx = madrip_ctx_new(&err);
    QVERIFY2(ctx, err.message);
    QString conf = QStringLiteral("gui-work/commands.conf");
    writeFile(conf, "[output]\n"
                    "format = pcm,lame-cli,gone\n"
                    "\n"
                    "# LAME, run\n"
                    "[command.lame-cli]\n"
                    "encode = lame --quiet -V %quality% - -\n"
                    "extension = mp3\n"
                    "option.quality = 2 (0 to 9): LAME's VBR quality\n"
                    "\n"
                    "[format.lame-cli]\n"
                    "quality = 4\n"
                    "\n"
                    "[command.gone]\n"
                    "encode = gone -\n"
                    "\n"
                    "[format.gone]\n");
    /* The window's context has the file's commands. */
    madrip_settings_options so;
    madrip_settings_options_init(&so);
    QByteArray path = conf.toUtf8();
    so.path = path.constData();
    madrip_settings *s = madrip_settings_new(ctx, &so, &err);
    QVERIFY2(s, err.message);
    madrip_settings_free(s);

    {
        SettingsDialog d(ctx, conf, conf);
        auto *tab = d.findChild<CommandsTab *>();
        QVERIFY(tab && showSettingsPage(d, "Commands"));
        d.resize(900, 640);
        d.show();
        QVERIFY(QTest::qWaitForWindowExposed(&d));
        auto *list = tab->findChild<QListWidget *>(QStringLiteral("commands"));
        auto field = [&](const char *name) {
            return tab->findChild<QLineEdit *>(
                QStringLiteral("command/") + QLatin1String(name));
        };
        auto *tags = tab->findChild<QComboBox *>(QStringLiteral("command/tags"));
        auto *options =
            tab->findChild<QTableWidget *>(QStringLiteral("command/options"));
        QVERIFY(list && tags && options && field("name"));
        QCOMPARE(list->count(), 2);
        QCOMPARE(field("name")->text(), QStringLiteral("lame-cli"));
        QCOMPARE(field("encode")->text(),
                 QStringLiteral("lame --quiet -V %quality% - -"));
        /* Tags: Auto, the default, as the file has none. */
        QCOMPARE(tags->currentData().toString(), QString());
        QCOMPARE(tags->currentText(), QStringLiteral("Auto (by the extension)"));
        QCOMPARE(tags->count(), 7);
        QCOMPARE(options->rowCount(), 1);
        QCOMPARE(options->item(0, 0)->text(), QStringLiteral("quality"));
        QCOMPARE(options->item(0, 1)->text(), QStringLiteral("2"));
        /* Its type in words; its range in the fields under the table. */
        QCOMPARE(options->item(0, 2)->text(), QStringLiteral("0 to 9 (a number)"));
        options->setCurrentCell(0, 0);
        auto *type = tab->findChild<QComboBox *>(QStringLiteral("command/option-type"));
        auto *max = tab->findChild<QSpinBox *>(QStringLiteral("command/option-max"));
        auto *choices = tab->findChild<QLineEdit *>(QStringLiteral("command/option-choices"));
        QVERIFY(type && max && choices);
        QCOMPARE(type->currentData().toString(), QStringLiteral("number"));
        QCOMPARE(max->value(), 9);
        QCOMPARE(options->item(0, 3)->text(), QStringLiteral("LAME's VBR quality"));
        QVERIFY(d.grab().save(QStringLiteral("gui-work/settings-commands.png")));

        /* Renamed, its range narrowed (the file's 4 out of it), tagged
         * ID3v2. */
        field("name")->setText(QStringLiteral("lame"));
        Q_EMIT field("name")->textEdited(QStringLiteral("lame"));
        QCOMPARE(list->item(0)->text(), QStringLiteral("lame"));
        max->setValue(3);
        QCOMPARE(options->item(0, 2)->text(), QStringLiteral("0 to 3 (a number)"));
        /* A choice, and back: the type's fields as they were. */
        type->setCurrentIndex(type->findData(QStringLiteral("choice")));
        choices->setText(QStringLiteral("fast, slow"));
        Q_EMIT choices->textEdited(choices->text());
        QCOMPARE(options->item(0, 2)->text(), QStringLiteral("fast, slow"));
        type->setCurrentIndex(type->findData(QStringLiteral("number")));
        QCOMPARE(options->item(0, 2)->text(), QStringLiteral("0 to 3 (a number)"));
        tags->setCurrentIndex(tags->findData(QStringLiteral("id3v2")));

        /* Another removed; one added. */
        list->setCurrentRow(1);
        QCOMPARE(field("name")->text(), QStringLiteral("gone"));
        for (QPushButton *b : tab->findChildren<QPushButton *>())
            if (b->text() == QLatin1String("Remove"))
                b->click();
        QCOMPARE(list->count(), 1);
        for (QPushButton *b : tab->findChildren<QPushButton *>())
            if (b->text() == QLatin1String("Add"))
                b->click();
        QCOMPARE(list->count(), 2);
        QCOMPARE(field("name")->text(), QStringLiteral("command"));
        field("name")->setText(QStringLiteral("opus-cli"));
        Q_EMIT field("name")->textEdited(QStringLiteral("opus-cli"));
        /* Changes input: only for a command that reads %input%. */
        auto *changes =
            tab->findChild<QCheckBox *>(QStringLiteral("command/changes_input"));
        QVERIFY(changes);
        QVERIFY(!changes->isEnabled());
        field("encode")->setText(QStringLiteral("opusenc --quiet %input% -"));
        QVERIFY(changes->isEnabled());
        changes->setChecked(true);
        field("extension")->setText(QStringLiteral("opus"));
        Q_EMIT field("extension")->textEdited(QStringLiteral("opus"));

        /* The Output tab's formats follow: lame ticked as lame-cli was,
         * gone gone, opus-cli there to tick. */
        auto *formats = d.findChild<QListWidget *>(QStringLiteral("output/format"));
        QVERIFY(formats);
        QStringList names;
        for (int i = 0; i < formats->count(); i++) {
            QListWidgetItem *it = formats->item(i);
            names << it->data(Qt::UserRole).toString();
            if (it->data(Qt::UserRole).toString() == QLatin1String("lame"))
                QCOMPARE(it->checkState(), Qt::Checked);
            if (it->data(Qt::UserRole).toString() == QLatin1String("opus-cli")) {
                QCOMPARE(it->text(), QStringLiteral("OPUS-CLI (.opus)"));
                it->setCheckState(Qt::Checked);
            }
        }
        QVERIFY(names.contains(QStringLiteral("lame")));
        QVERIFY(names.contains(QStringLiteral("opus-cli")));
        QVERIFY(!names.contains(QStringLiteral("lame-cli")));
        QVERIFY(!names.contains(QStringLiteral("gone")));

        d.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Save)->click();
        QCOMPARE(d.result(), int(QDialog::Accepted));
    }
    QByteArray saved = readFile(conf);
    QVERIFY2(saved.contains("format = pcm,lame,opus-cli\n"), saved);
    QVERIFY2(!saved.contains("lame-cli") && !saved.contains("gone"), saved);
    /* Renamed: a section written afresh, at the end. */
    QVERIFY2(saved.contains("[command.lame]\n"
                            "encode = lame --quiet -V %quality% - -\n"
                            "extension = mp3\n"
                            "tags = id3v2\n"
                            "option.quality = 2 (0 to 3): LAME's VBR quality\n"),
             saved);
    QVERIFY2(saved.contains("[command.opus-cli]\n"
                            "encode = opusenc --quiet %input% -\n"
                            "extension = opus\n"
                            "changes_input = true\n"),
             saved);
    /* 4 is not in 0 to 3: out, its empty section with it. */
    QVERIFY2(!saved.contains("[format.lame]"), saved);

    /* madrip reads it: the commands are formats. */
    madrip_ctx *fresh = madrip_ctx_new(&err);
    s = madrip_settings_new(fresh, &so, &err);
    QVERIFY2(s, err.message);
    QVERIFY(madrip_encoder_find(fresh, "lame") &&
            madrip_encoder_find(fresh, "opus-cli") &&
            !madrip_encoder_find(fresh, "lame-cli"));
    madrip_settings_free(s);
    madrip_ctx_free(fresh);

    /* A name that is madrip's own: refused, saying so, nothing saved. */
    {
        SettingsDialog d(ctx, conf, conf);
        auto *tab = d.findChild<CommandsTab *>();
        auto *name = tab->findChild<QLineEdit *>(QStringLiteral("command/name"));
        name->setText(QStringLiteral("flac"));
        Q_EMIT name->textEdited(QStringLiteral("flac"));
        QString said;
        QTimer::singleShot(25, qApp, [&said] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (box) {
                said = box->text();
                box->accept();
            }
        });
        d.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Save)->click();
        QVERIFY2(said.contains(QStringLiteral("madrip's own formats")), qPrintable(said));
        QCOMPARE(d.result(), int(QDialog::Rejected));
    }
    QCOMPARE(readFile(conf), saved);
    madrip_ctx_free(ctx);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: test_gui DISC.cue\n");
        return 2;
    }
    image = QString::fromLocal8Bit(argv[1]);
    qputenv("QT_QPA_PLATFORM", "offscreen");
    /* No desktop's colour scheme either: no session bus, so no portal. */
    qputenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/nonexistent/madrip-test");
    QApplication app(argc, argv);
    /* Never the machine's own drive: only what a test opens. */
    MainWindow::setReadsByItself(false);
    TestGui t;
    /* QtTest's own arguments, such as a test's name, after the image. */
    QVector<char *> args{argv[0]};
    for (int i = 2; i < argc; i++)
        args.append(argv[i]);
    return QTest::qExec(&t, static_cast<int>(args.size()), args.data());
}

#include "test_gui.moc"

/* Verify and Repair: a rip of the test image checked from its files, and
 * a repair that cannot reach the CTDB, which fails cleanly. */
void TestGui::verifyAndRepair()
{
    QString conf = QStringLiteral("gui-work/check.conf");
    writeFile(conf, "[output]\n"
                    "format = wav\n"
                    "directory = gui-work/check\n"
                    "naming = %tracknumber%\n"
                    "deemphasis = never\n"
                    "[metadata]\n"
                    "providers = cdtext\n"
                    "[verify]\n"
                    "methods = none\n"
                    "[ctdb]\n"
                    "server = http://127.0.0.1:9\n");
    MainWindow w(conf);
    w.show();
    auto *drives = w.findChild<QComboBox *>(QStringLiteral("drives"));
    auto *read = w.findChild<QAction *>(QStringLiteral("read"));
    auto *rip = w.findChild<QAction *>(QStringLiteral("rip"));
    auto *verify = w.findChild<QAction *>(QStringLiteral("verify"));
    auto *repair = w.findChild<QAction *>(QStringLiteral("repair"));
    auto *log = w.findChild<QPlainTextEdit *>();
    QVERIFY(drives && read && rip && verify && repair && log);
    QVERIFY(verify->isEnabled() && repair->isEnabled());
    drives->addItem(QStringLiteral("disc.cue"), image);
    drives->setCurrentIndex(drives->count() - 1);
    read->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(rip->isEnabled(), 20000);
    rip->trigger();
    QVERIFY(!verify->isEnabled()); /* not while ripping */
    QTRY_VERIFY_WITH_TIMEOUT(read->isEnabled(), 30000);
    QStringList cues = QDir(QStringLiteral("gui-work/check"))
                           .entryList({QStringLiteral("*.cue")});
    QCOMPARE(cues.size(), 1);
    QString cue = QStringLiteral("gui-work/check/") + cues[0];

    w.verifyRip(cue);
    QVERIFY(!verify->isEnabled() && !read->isEnabled());
    QTRY_VERIFY_WITH_TIMEOUT(verify->isEnabled(), 30000);
    QVERIFY(log->toPlainText().contains(QStringLiteral("Track 03: ")));
    QVERIFY(w.statusBar()->currentMessage().contains(
        QStringLiteral("3 tracks read")));
    QVERIFY(rip->isEnabled()); /* the disc's session is kept */

    /* No CTDB to ask: an error, nothing written, the window usable. */
    w.repairRip(cue, QStringLiteral("gui-work/repaired"));
    QTRY_VERIFY_WITH_TIMEOUT(repair->isEnabled(), 30000);
    QVERIFY(!w.statusBar()->currentMessage().isEmpty());
    QVERIFY(!QFile::exists(QStringLiteral("gui-work/repaired/") + cues[0]));
    QVERIFY(read->isEnabled());
}

void TestGui::discNotices()
{
    /* What the watch tells the window, told it here: the tests have no
     * watch, which would look at real drives. */
    QString conf = QStringLiteral("gui-work/notices.conf");
    writeFile(conf, "[output]\n"
                    "format = pcm\n"
                    "directory = gui-work/rips\n"
                    "[metadata]\n"
                    "providers = cdtext\n"
                    "[verify]\n"
                    "methods = none\n");
    MainWindow w(conf);
    w.show();
    auto *drives = w.findChild<QComboBox *>(QStringLiteral("drives"));
    auto *table = w.findChild<QTableWidget *>(QStringLiteral("tracks"));
    auto *read = w.findChild<QAction *>(QStringLiteral("read"));
    auto *rip = w.findChild<QAction *>(QStringLiteral("rip"));
    auto *log = w.findChild<QPlainTextEdit *>(QStringLiteral("log"));
    QVERIFY(drives && table && read && rip && log);
    drives->addItem(QStringLiteral("disc.cue"), image);
    drives->setCurrentIndex(drives->count() - 1);
    read->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(rip->isEnabled(), 20000);

    /* A disc image chosen: the drives' news leaves it. */
    const QString drive = QStringLiteral("/nonexistent/madrip-drive");
    w.discChanged(false, drive);
    w.discChanged(true, drive);
    QCOMPARE(table->rowCount(), 3);
    QVERIFY(rip->isEnabled());

    /* A drive chosen: its disc taken out clears the list. */
    drives->addItem(QStringLiteral("A drive"), drive);
    drives->setCurrentIndex(drives->count() - 1);
    w.discChanged(false, drive);
    QCOMPARE(table->rowCount(), 0);
    QVERIFY(!rip->isEnabled());
    QVERIFY(log->toPlainText().contains(QStringLiteral("taken out")));

#ifndef Q_OS_MACOS
    /* Another drive's disc: said, not read. */
    w.discChanged(true, QStringLiteral("/nonexistent/other-drive"));
    QVERIFY(read->isEnabled());
    QVERIFY(
        log->toPlainText().contains(QStringLiteral("not the drive chosen")));
#endif

    /* Its own: read, here failing, as there is no such drive.  Another
     * put in while it reads: read once that is done. */
    const QString isIn = QStringLiteral("A disc is in %1.").arg(drive);
    w.discChanged(true, drive);
    QVERIFY(!read->isEnabled());
    w.discChanged(true, drive);
    QCOMPARE(log->toPlainText().count(isIn), 1);
    QTRY_COMPARE_WITH_TIMEOUT(log->toPlainText().count(isIn), 2, 20000);
    QTRY_VERIFY_WITH_TIMEOUT(read->isEnabled(), 20000);
    QVERIFY(log->toPlainText().contains(QStringLiteral("madrip-drive")));

    /* The drive unplugged: the default chosen, the list made again
     * (the machine's drives, which the window lists but never reads
     * here), without it. */
    QCOMPARE(drives->currentData().toString(), drive);
    w.driveChanged(false, drive);
    QCOMPARE(drives->currentIndex(), 0);
    QVERIFY(drives->findData(drive) < 0);
    QVERIFY(log->toPlainText().contains(QStringLiteral("unplugged")));
    /* One plugged in: listed if the system lists it, which this one is
     * not; said, either way. */
    w.driveChanged(true, drive);
    QVERIFY(log->toPlainText().contains(QStringLiteral("plugged in")));
    QVERIFY(read->isEnabled());
}
