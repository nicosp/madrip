/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "aboutdialog.h"

#include <QApplication>
#include <QTabWidget>
#include <QPlainTextEdit>
#include <QMessageBox>
#include <QListWidget>
#include <QFontDatabase>
#include <QFile>
#include <QClipboard>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QLabel>
#include <QPushButton>
#include <QSplitter>
#include <QTableWidget>
#include <QVBoxLayout>

#include <madrip-app/madrip-app.h>

namespace {

struct Row {
    QString name, version, license;
};

/* libmadrip's libraries, then the window's own. */
QVector<Row> rows()
{
    QVector<Row> r;
    madrip_component c;
    for (size_t i = 0; madrip_component_get(i, &c); i++)
        r.push_back({QString::fromUtf8(c.name), QString::fromUtf8(c.version),
                     QString::fromUtf8(c.license)});
    /* libmadrip-app is built with the program, from the same sources. */
    r.insert(1, {QStringLiteral("libmadrip-app"),
                 QString::fromUtf8(madrip_version()),
                 QStringLiteral("GPL-3.0-or-later")});
    r.push_back({QStringLiteral("Qt"), QString::fromLatin1(qVersion()),
                 QStringLiteral("LGPL-3.0-only")});
    /* The window's icons, where the desktop has none (gui/icons). */
    r.push_back({QStringLiteral("Lucide"), QStringLiteral("icons"),
                 QStringLiteral("ISC, MIT")});
    return r;
}

/* The libraries by others, by name: "libcdio, ..., Qt". */
QString others()
{
    QStringList names;
    for (const Row &row : rows())
        if (!row.name.startsWith(QLatin1String("libmadrip")))
            names << row.name;
    return names.join(QStringLiteral(", "));
}

} // namespace

/* "Copyright © 2026 ...": a wide literal, so the © is right whatever
 * the compiler's narrow character set. */
static QString copyright()
{
    return QStringLiteral("Copyright \u00a9 %1 %2")
        .arg(QStringLiteral(MADRIP_COPYRIGHT_YEARS),
             QString::fromUtf8(MADRIP_COPYRIGHT_HOLDER));
}

QString AboutDialog::versions()
{
    QString text = QStringLiteral("madrip %1\n")
                       .arg(QString::fromUtf8(madrip_version()));
    for (const Row &row : rows())
        text += QStringLiteral("  %1 %2 %3\n")
                    .arg(row.name, -18)
                    .arg(row.version, -28)
                    .arg(row.license);
    return text + QLatin1Char('\n') + copyright() + QLatin1Char('\n');
}

static QString resource(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return QString();
    return QString::fromUtf8(f.readAll());
}

QString AboutDialog::notice(const QString &library)
{
    /* madrip's own, and libcdio's: the GPL, as madrip is. */
    if (library.startsWith(QLatin1String("libmadrip")) ||
        library.startsWith(QLatin1String("libcdio")))
        return tr("%1 is free software under the GNU General Public "
                  "License, version 3 or later: the License tab has it.")
            .arg(library);
    if (library == QLatin1String("Qt"))
        return resource(QStringLiteral(":/notices/Qt")) +
               QLatin1Char('\n') + resource(QStringLiteral(":/notices/LGPL-3.0"));
    QString text = resource(QStringLiteral(":/notices/") + library);
    if (library == QLatin1String("libFLAC"))
        text += QLatin1Char('\n') +
                tr("libFLAC reads and writes Ogg FLAC with libogg:") +
                QStringLiteral("\n\n") +
                resource(QStringLiteral(":/notices/libogg"));
    return text;
}

/* The names in AUTHORS, from the program's resources. */
QStringList AboutDialog::authors()
{
    QFile f(QStringLiteral(":/text/AUTHORS"));
    QStringList names;
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return names;
    for (const QString &line :
         QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'))) {
        QString name = line.trimmed();
        if (!name.isEmpty() && !name.startsWith(QLatin1Char('#')))
            names << name;
    }
    return names;
}

AboutDialog::AboutDialog(QWidget *parent) : QDialog(parent)
{
    setWindowTitle(tr("About madrip"));
    auto *tabs = new QTabWidget;
    tabs->setObjectName(QStringLiteral("tabs"));

    /* About: what madrip is, whose, under what. */
    auto *icon = new QLabel;
    icon->setPixmap(QApplication::windowIcon().pixmap(96, 96));
    icon->setAlignment(Qt::AlignTop);
    auto *text = new QLabel(
        tr("<h2>madrip %1</h2>"
           "<p>Reads audio CDs exactly: every track checked against "
           "AccurateRip, tagged from MusicBrainz, written to FLAC, MP3, "
           "WAV or raw PCM with a cue sheet and a checksummed log.</p>"
           "<p>%2</p>"
           "<p>Free software, under the "
           "<a href=\"https://www.gnu.org/licenses/gpl-3.0.html\">GNU "
           "General Public License</a>, version 3 or later.</p>"
           "<p>madrip would not have been possible without the work of "
           "the people behind the libraries it is built on: %3. Thank "
           "you. The Libraries tab has their copyright notices and "
           "licenses.</p>"
           "<p><a href=\"https://github.com/nicosp/madrip\">"
           "github.com/nicosp/madrip</a></p>")
            .arg(QString::fromUtf8(madrip_version()).toHtmlEscaped(),
                 copyright().toHtmlEscaped(), others().toHtmlEscaped()));
    text->setWordWrap(true);
    text->setOpenExternalLinks(true);
    text->setTextInteractionFlags(Qt::TextBrowserInteraction);
    text->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    auto *aboutPage = new QWidget;
    auto *aboutLayout = new QHBoxLayout(aboutPage);
    aboutLayout->addWidget(icon);
    aboutLayout->addWidget(text, 1);
    tabs->addTab(aboutPage, tr("About"));

    /* Authors: AUTHORS, the copyright's holders. */
    auto *authorsPage = new QWidget;
    auto *authorsLayout = new QVBoxLayout(authorsPage);
    auto *intro = new QLabel(tr("madrip is written by its authors, who "
                                "hold its copyright together:"));
    intro->setWordWrap(true);
    authorsLayout->addWidget(intro);
    auto *names = new QListWidget;
    names->setObjectName(QStringLiteral("authors"));
    names->addItems(authors());
    names->setSelectionMode(QAbstractItemView::NoSelection);
    names->setFocusPolicy(Qt::NoFocus);
    authorsLayout->addWidget(names, 1);
    tabs->addTab(authorsPage, tr("Authors"));

    /* Libraries: as they say their versions now. */
    QVector<Row> list = rows();
    auto *table = new QTableWidget(static_cast<int>(list.size()), 3);
    table->setObjectName(QStringLiteral("libraries"));
    table->setHorizontalHeaderLabels(
        {tr("Library"), tr("Version"), tr("License")});
    table->verticalHeader()->hide();
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->horizontalHeader()->setSectionResizeMode(
        QHeaderView::ResizeToContents);
    table->horizontalHeader()->setStretchLastSection(true);
    for (int i = 0; i < list.size(); i++) {
        table->setItem(i, 0, new QTableWidgetItem(list[i].name));
        table->setItem(i, 1, new QTableWidgetItem(list[i].version));
        table->setItem(i, 2, new QTableWidgetItem(list[i].license));
    }
    /* Below it, the one chosen's copyright notice and license. */
    auto *notice = new QPlainTextEdit;
    notice->setObjectName(QStringLiteral("notice"));
    notice->setReadOnly(true);
    notice->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    connect(table, &QTableWidget::currentCellChanged, notice,
            [table, notice](int row) {
                if (row >= 0)
                    notice->setPlainText(
                        AboutDialog::notice(table->item(row, 0)->text()));
            });
    auto *libraries = new QSplitter(Qt::Vertical);
    libraries->addWidget(table);
    libraries->addWidget(notice);
    libraries->setStretchFactor(1, 1);
    table->setCurrentCell(0, 0);
    tabs->addTab(libraries, tr("Libraries"));

    /* License: COPYING, the GPL in full. */
    auto *license = new QPlainTextEdit;
    license->setObjectName(QStringLiteral("license"));
    license->setReadOnly(true);
    license->setLineWrapMode(QPlainTextEdit::NoWrap);
    license->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    QFile copying(QStringLiteral(":/text/COPYING"));
    if (copying.open(QIODevice::ReadOnly | QIODevice::Text))
        license->setPlainText(QString::fromUtf8(copying.readAll()));
    tabs->addTab(license, tr("License"));

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    QPushButton *copy =
        buttons->addButton(tr("Copy versions"), QDialogButtonBox::ActionRole);
    copy->setToolTip(tr("Put madrip's and its libraries' versions on the "
                        "clipboard, for a bug report"));
    connect(copy, &QPushButton::clicked, this,
            [] { QApplication::clipboard()->setText(versions()); });
    QPushButton *qt =
        buttons->addButton(tr("About Qt"), QDialogButtonBox::ActionRole);
    connect(qt, &QPushButton::clicked, this, [this] {
        QMessageBox::aboutQt(this);
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(tabs, 1);
    layout->addWidget(buttons);
    resize(600, 500);
}
