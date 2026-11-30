/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "aboutdialog.h"

#include <QApplication>
#include <QClipboard>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QLabel>
#include <QPushButton>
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
    return r;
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

AboutDialog::AboutDialog(QWidget *parent) : QDialog(parent)
{
    setWindowTitle(tr("About madrip"));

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
           "<p><a href=\"https://github.com/nicosp/madrip\">"
           "github.com/nicosp/madrip</a></p>")
            .arg(QString::fromUtf8(madrip_version()).toHtmlEscaped(),
                 copyright().toHtmlEscaped()));
    text->setWordWrap(true);
    text->setOpenExternalLinks(true);
    text->setTextInteractionFlags(Qt::TextBrowserInteraction);

    auto *top = new QHBoxLayout;
    top->addWidget(icon);
    top->addWidget(text, 1);

    /* The libraries, as they say their versions now. */
    QVector<Row> list = rows();
    auto *table = new QTableWidget(static_cast<int>(list.size()), 3);
    table->setObjectName(QStringLiteral("libraries"));
    table->setHorizontalHeaderLabels(
        {tr("Library"), tr("Version"), tr("License")});
    table->verticalHeader()->hide();
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionMode(QAbstractItemView::NoSelection);
    table->setFocusPolicy(Qt::NoFocus);
    table->horizontalHeader()->setSectionResizeMode(
        QHeaderView::ResizeToContents);
    table->horizontalHeader()->setStretchLastSection(true);
    for (int i = 0; i < list.size(); i++) {
        table->setItem(i, 0, new QTableWidgetItem(list[i].name));
        table->setItem(i, 1, new QTableWidgetItem(list[i].version));
        table->setItem(i, 2, new QTableWidgetItem(list[i].license));
    }

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    QPushButton *copy =
        buttons->addButton(tr("Copy versions"), QDialogButtonBox::ActionRole);
    copy->setToolTip(tr("Put madrip's and its libraries' versions on the "
                        "clipboard, for a bug report"));
    connect(copy, &QPushButton::clicked, this,
            [] { QApplication::clipboard()->setText(versions()); });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto *layout = new QVBoxLayout(this);
    layout->addLayout(top);
    layout->addWidget(new QLabel(tr("Libraries:")));
    layout->addWidget(table, 1);
    layout->addWidget(buttons);
    resize(560, 520);
}
