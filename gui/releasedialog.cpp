/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "releasedialog.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace {

enum Column { Release,
              Date,
              Country,
              Label,
              Catalogue,
              Barcode,
              Disc,
              Source,
              Match,
              Columns };

constexpr int IndexRole = Qt::UserRole;      /* in the releases */
constexpr int PlainRole = Qt::UserRole + 1;  /* plain() of its columns */

/* @key's values in @r's album tags, ", " between them. */
QString tagOf(const ReleaseInfo &r, const char *key)
{
    QStringList values;
    for (const auto &t : r.albumTags)
        if (t.first == QLatin1String(key) && !values.contains(t.second))
            values << t.second;
    return values.join(QStringLiteral(", "));
}

/* As numbers are compared, however they are printed: no spaces, dashes
 * or dots, in lower case; a number without the zeros before it, which a
 * barcode has as an EAN and not as a UPC. */
QString plain(const QString &s)
{
    static const QRegularExpression between(QStringLiteral("[\\s.\\-]+"));
    static const QRegularExpression zeros(QStringLiteral("^0+(?=\\d+$)"));
    QString p = s.toLower();
    p.remove(between);
    p.remove(zeros);
    return p;
}

} // namespace

ReleaseDialog::ReleaseDialog(const QVector<ReleaseInfo> &releases, int chosen,
                             const QString &text, const QString &accept,
                             const QString &reject, QWidget *parent)
    : QDialog(parent), filter_(new QLineEdit), count_(new QLabel),
      list_(new QTreeWidget),
      none_(new QCheckBox(tr("None of them: tag with what the disc says")))
{
    setObjectName(QStringLiteral("releaseDialog"));
    setWindowTitle(tr("Which release?"));
    auto *layout = new QVBoxLayout(this);
    auto *why = new QLabel(text);
    why->setWordWrap(true);
    layout->addWidget(why);
    filter_->setObjectName(QStringLiteral("releaseFilter"));
    filter_->setPlaceholderText(tr("Barcode, catalogue number, label, "
                                   "country… as on the case"));
    filter_->setClearButtonEnabled(true);
    count_->setObjectName(QStringLiteral("releaseCount"));
    auto *top = new QHBoxLayout;
    top->addWidget(filter_, 1);
    top->addWidget(count_);
    layout->addLayout(top);

    list_->setObjectName(QStringLiteral("releases"));
    list_->setHeaderLabels({tr("Release"), tr("Date"), tr("Country"),
                            tr("Label"), tr("Catalogue number"),
                            tr("Barcode"), tr("Disc"), tr("Source"),
                            tr("Match")});
    list_->setRootIsDecorated(false);
    list_->setAllColumnsShowFocus(true);
    list_->setUniformRowHeights(true);
    list_->setAlternatingRowColors(true);
    QTreeWidgetItem *current = nullptr;
    for (int i = 0; i < releases.size(); i++) {
        const ReleaseInfo &r = releases[i];
        auto *item = new QTreeWidgetItem;
        item->setText(Release, r.artist.isEmpty()
                                   ? r.album
                                   : QStringLiteral("%1 – %2").arg(r.artist,
                                                                   r.album));
        item->setText(Date, r.date);
        item->setText(Country, tagOf(r, "RELEASECOUNTRY"));
        item->setText(Label, tagOf(r, "LABEL"));
        item->setText(Catalogue, tagOf(r, "CATALOGNUMBER"));
        item->setText(Barcode, tagOf(r, "BARCODE"));
        const QString disc = tagOf(r, "DISCNUMBER"),
                      discs = tagOf(r, "DISCTOTAL");
        /* Of one: nothing to tell apart. */
        if (!disc.isEmpty() && discs != QLatin1String("1"))
            item->setText(Disc, discs.isEmpty()
                                    ? disc
                                    : tr("%1 of %2").arg(disc, discs));
        /* "Discogs 406182: ..." and "freedb: ...": the CTDB's own. */
        item->setText(Source, r.provider == QLatin1String("ctdb")
                                  ? r.description.section(QLatin1Char(':'), 0, 0)
                              : r.provider == QLatin1String("musicbrainz")
                                  ? QStringLiteral("MusicBrainz")
                              : r.provider == QLatin1String("cdtext")
                                  ? QStringLiteral("CD-Text")
                                  : r.provider);
        item->setText(Match, r.searched ? tr("Search")
                             : r.exact  ? tr("This disc")
                                        : tr("Close"));
        item->setToolTip(Release, r.description);
        QStringList all;
        for (int c = 0; c < Columns; c++)
            all << plain(item->text(c));
        item->setData(0, PlainRole, all.join(QLatin1Char('\n')));
        item->setData(0, IndexRole, i);
        list_->addTopLevelItem(item);
        if (i == chosen)
            current = item;
    }
    /* As found, the best first, until a column's header is clicked. */
    list_->header()->setSortIndicator(-1, Qt::AscendingOrder);
    list_->setSortingEnabled(true);
    for (int c = 0; c < Columns; c++) {
        list_->resizeColumnToContents(c);
        list_->setColumnWidth(c, qMin(list_->columnWidth(c), 200));
    }
    layout->addWidget(list_, 1);
    none_->setObjectName(QStringLiteral("noRelease"));
    layout->addWidget(none_);

    auto *buttons = new QDialogButtonBox;
    accept_ = buttons->addButton(accept, QDialogButtonBox::AcceptRole);
    accept_->setDefault(true);
    buttons->addButton(reject, QDialogButtonBox::RejectRole);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    connect(filter_, &QLineEdit::textChanged, this, &ReleaseDialog::filter);
    connect(list_, &QTreeWidget::itemDoubleClicked, this, &QDialog::accept);
    /* One or the other: a release, or none. */
    connect(list_, &QTreeWidget::itemSelectionChanged, this, [this] {
        if (!list_->selectedItems().isEmpty())
            none_->setChecked(false);
        showChoice();
    });
    connect(none_, &QCheckBox::toggled, this, [this](bool on) {
        if (on)
            list_->clearSelection();
        showChoice();
    });
    if (current) {
        list_->setCurrentItem(current);
        list_->scrollToItem(current);
    } else {
        none_->setChecked(true);
    }
    filter(QString());
    resize(1040, 460);
    filter_->setFocus();
}

void ReleaseDialog::filter(const QString &words)
{
    /* All of it as one, for a barcode typed with its spaces; where no
     * release has that, each word somewhere. */
    const QString whole = plain(words);
    const QStringList each =
        words.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    bool asOne = false;
    for (int i = 0; i < list_->topLevelItemCount() && !asOne; i++)
        asOne = list_->topLevelItem(i)->data(0, PlainRole).toString().contains(whole);
    int shown = 0;
    for (int i = 0; i < list_->topLevelItemCount(); i++) {
        QTreeWidgetItem *item = list_->topLevelItem(i);
        const QString text = item->data(0, PlainRole).toString();
        bool match = !asOne || text.contains(whole);
        for (const QString &w : each)
            match = match && (asOne || text.contains(plain(w)));
        item->setHidden(!match);
        /* Not chosen unseen. */
        if (!match && item->isSelected())
            item->setSelected(false);
        shown += match;
    }
    count_->setText(tr("%1 of %2").arg(shown).arg(list_->topLevelItemCount()));
    showChoice();
}

void ReleaseDialog::showChoice()
{
    accept_->setEnabled(none_->isChecked() || !list_->selectedItems().isEmpty());
}

int ReleaseDialog::release() const
{
    const QList<QTreeWidgetItem *> chosen = list_->selectedItems();
    return chosen.isEmpty() ? -1 : chosen.first()->data(0, IndexRole).toInt();
}
