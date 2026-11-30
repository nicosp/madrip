/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * madrip-gui's window against the test image, on Qt's offscreen
 * platform: read the disc, choose a release, rip some tracks; and the
 * settings dialog keeping a file as it was.  test_gui DISC.cue
 */

#include <QAction>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QPushButton>
#include <QTableWidget>
#include <QTest>

#include "mainwindow.h"
#include "settingsdialog.h"

static QString image;

class TestGui : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void readAndRip();
    void settingsKeepTheFile();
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
                    "[accuraterip]\n"
                    "enabled = false\n");
    MainWindow w(conf);
    w.show();
    auto *drives = w.findChild<QComboBox *>(QStringLiteral("drives"));
    auto *release = w.findChild<QComboBox *>(QStringLiteral("release"));
    auto *table = w.findChild<QTableWidget *>(QStringLiteral("tracks"));
    auto *read = w.findChild<QAction *>(QStringLiteral("read"));
    auto *rip = w.findChild<QAction *>(QStringLiteral("rip"));
    QVERIFY(drives && release && table && read && rip);
    QVERIFY(!rip->isEnabled());

    drives->addItem(QStringLiteral("disc.cue"), image);
    drives->setCurrentIndex(drives->count() - 1);
    read->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(rip->isEnabled(), 20000);

    /* The TOC, and CD-Text's release, chosen by disc ID. */
    QCOMPARE(table->rowCount(), 3);
    QCOMPARE(release->count(), 2);
    QCOMPARE(release->currentIndex(), 1);
    QCOMPARE(table->item(0, 2)->text(), QStringLiteral("First"));
    QCOMPARE(table->item(0, 3)->text(), QStringLiteral("A. Singer"));
    QCOMPARE(table->item(1, 4)->text(), QStringLiteral("0:14"));
    /* None: the titles go. */
    release->setCurrentIndex(0);
    QCOMPARE(table->item(0, 2)->text(), QString());
    release->setCurrentIndex(1);
    QCOMPARE(table->item(0, 2)->text(), QStringLiteral("First"));

    /* Tracks 1 and 2. */
    table->item(2, 0)->setCheckState(Qt::Unchecked);
    rip->trigger();
    QVERIFY(!rip->isEnabled());
    QTRY_VERIFY_WITH_TIMEOUT(read->isEnabled(), 30000);
    QCOMPARE(table->item(0, 5)->text(), QStringLiteral("Read, not checked"));
    QCOMPARE(table->item(1, 5)->text(), QStringLiteral("Read, not checked"));
    QCOMPARE(table->item(2, 5)->text(), QString());
    QVERIFY(QFile::exists(QStringLiteral("gui-work/rips/01.pcm")));
    QVERIFY(QFile::exists(QStringLiteral("gui-work/rips/02.pcm")));
    QVERIFY(!QFile::exists(QStringLiteral("gui-work/rips/03.pcm")));
    QCOMPARE(QFile(QStringLiteral("gui-work/rips/02.pcm")).size(),
             qint64(1050) * 2352);
    /* A session rips once: read again to rip again. */
    QVERIFY(!rip->isEnabled());

    /* What it looks like, for whoever wants to see. */
    QVERIFY(w.grab().save(QStringLiteral("gui-work/window.png")));
}

void TestGui::settingsKeepTheFile()
{
    madrip_error err;
    madrip_ctx *ctx = nullptr;
    QCOMPARE(madrip_ctx_new(&ctx, &err), MADRIP_OK);
    QString conf = QStringLiteral("gui-work/kept.conf");
    QByteArray text = "# Mine, as I wrote it.\n"
                      "[output]\n"
                      "format=pcm\n"
                      "\n"
                      "[drive]\n"
                      "Paranoia = Overlap\n"
                      "[accuraterip]\n"
                      "enabled = yes\n"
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
    QApplication app(argc, argv);
    TestGui t;
    char *args[] = {argv[0]};
    return QTest::qExec(&t, 1, args);
}

#include "test_gui.moc"
