/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "tagdialog.h"

#include <QComboBox>
#include <QCompleter>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSet>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QVBoxLayout>

#include <madrip/vocab.h>

namespace {

enum { KeyColumn,
       ValueColumn };

/* The tags people set most, as Picard names them: to complete a key. */
const char *const commonKeys[] = {
    "ALBUM",
    "ALBUMARTIST",
    "ALBUMARTISTSORT",
    "ALBUMSORT",
    "ARRANGER",
    "ARTIST",
    "ARTISTS",
    "ARTISTSORT",
    "ASIN",
    "BARCODE",
    "BPM",
    "CATALOGNUMBER",
    "COMMENT",
    "COMPILATION",
    "COMPOSER",
    "COMPOSERSORT",
    "CONDUCTOR",
    "COPYRIGHT",
    "DATE",
    "DISCNUMBER",
    "DISCSUBTITLE",
    "DISCTOTAL",
    "ENGINEER",
    "GENRE",
    "GROUPING",
    "ISRC",
    "LABEL",
    "LANGUAGE",
    "LYRICIST",
    "MEDIA",
    "MIXER",
    "MOOD",
    "ORIGINALDATE",
    "ORIGINALYEAR",
    "PERFORMER",
    "PRODUCER",
    "RELEASECOUNTRY",
    "RELEASESTATUS",
    "RELEASETYPE",
    "REMIXER",
    "SCRIPT",
    "TITLE",
    "TITLESORT",
    "TRACKNUMBER",
    "TRACKTOTAL",
};

/* Keys completed from those above and the pages' own; values, for a key
 * with a vocabulary (GENRE, RELEASECOUNTRY...), from it. */
class TagDelegate : public QStyledItemDelegate {
  public:
    TagDelegate(const QStringList &keys, QObject *parent)
        : QStyledItemDelegate(parent), keys_(keys)
    {
    }

    QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &,
                          const QModelIndex &index) const override
    {
        auto *edit = new QLineEdit(parent);
        QStringList words;
        if (index.column() == KeyColumn) {
            words = keys_;
        } else {
            QByteArray key = index.siblingAtColumn(KeyColumn)
                                 .data()
                                 .toString()
                                 .trimmed()
                                 .toUpper()
                                 .toUtf8();
            const char *const *values = nullptr;
            size_t n = madrip_vocab_get(key.constData(), &values);
            for (size_t i = 0; i < n; i++)
                words << QString::fromUtf8(values[i]);
        }
        if (!words.isEmpty()) {
            auto *completer = new QCompleter(words, edit);
            completer->setCaseSensitivity(Qt::CaseInsensitive);
            completer->setFilterMode(Qt::MatchContains);
            edit->setCompleter(completer);
        }
        return edit;
    }

  private:
    QStringList keys_;
};

} // namespace

TagDialog::TagDialog(const QVector<Page> &pages, int current,
                     QWidget *parent)
    : QDialog(parent), pages_(pages), pageBox_(new QComboBox),
      table_(new QTableWidget(0, 2)), problem_(new QLabel)
{
    setWindowTitle(tr("Tags"));
    setObjectName(QStringLiteral("tagDialog"));
    pageBox_->setObjectName(QStringLiteral("tagPage"));
    table_->setObjectName(QStringLiteral("tagTable"));
    problem_->setObjectName(QStringLiteral("tagProblem"));
    for (const Page &p : pages_)
        pageBox_->addItem(p.title);

    QSet<QString> seen;
    QStringList keys;
    for (const char *k : commonKeys)
        if (!seen.contains(QString::fromLatin1(k))) {
            seen.insert(QString::fromLatin1(k));
            keys << QString::fromLatin1(k);
        }
    for (const Page &p : pages_)
        for (const auto &t : p.tags)
            if (!seen.contains(t.first)) {
                seen.insert(t.first);
                keys << t.first;
            }
    keys.sort();

    table_->setHorizontalHeaderLabels({tr("Tag"), tr("Value")});
    table_->verticalHeader()->hide();
    table_->horizontalHeader()->setSectionResizeMode(
        KeyColumn, QHeaderView::Interactive);
    table_->horizontalHeader()->setStretchLastSection(true);
    table_->setColumnWidth(KeyColumn, 200);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setItemDelegate(new TagDelegate(keys, table_));

    auto *add = new QPushButton(tr("&Add"));
    add->setObjectName(QStringLiteral("tagAdd"));
    add->setToolTip(tr("A tag more; a key twice for several values"));
    auto *remove = new QPushButton(tr("&Remove"));
    remove->setObjectName(QStringLiteral("tagRemove"));
    remove->setToolTip(tr("Take the selected tags out"));
    connect(add, &QPushButton::clicked, this, [this] {
        addRow(QString(), QString());
        int row = table_->rowCount() - 1;
        table_->setCurrentCell(row, KeyColumn);
        table_->editItem(table_->item(row, KeyColumn));
    });
    connect(remove, &QPushButton::clicked, this, [this] {
        QList<int> rows;
        for (const QModelIndex &i : table_->selectionModel()->selectedRows())
            rows << i.row();
        if (rows.isEmpty() && table_->currentRow() >= 0)
            rows << table_->currentRow();
        std::sort(rows.begin(), rows.end(), std::greater<int>());
        for (int row : rows)
            table_->removeRow(row);
    });

    auto *note = new QLabel(
        tr("As the release gives them, with what you typed over them. The "
           "album's go to every track; a track's over the album's. An empty "
           "value takes a tag out. The track numbers, and the disc's own "
           "ISRCs and barcode, are added as it is ripped."));
    note->setWordWrap(true);
    problem_->setWordWrap(true);
    problem_->setStyleSheet(QStringLiteral("color: #d32f2f;"));
    problem_->hide();

    auto *buttons =
        new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &TagDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto *rowButtons = new QHBoxLayout;
    rowButtons->addWidget(add);
    rowButtons->addWidget(remove);
    rowButtons->addStretch(1);
    auto *v = new QVBoxLayout(this);
    v->addWidget(pageBox_);
    v->addWidget(table_, 1);
    v->addLayout(rowButtons);
    v->addWidget(note);
    v->addWidget(problem_);
    v->addWidget(buttons);
    resize(620, 520);

    connect(pageBox_, &QComboBox::currentIndexChanged, this,
            &TagDialog::showPage);
    current = qBound(0, current, int(pages_.size()) - 1);
    pageBox_->setCurrentIndex(current);
    showPage(current);
}

void TagDialog::addRow(const QString &key, const QString &value)
{
    int row = table_->rowCount();
    table_->insertRow(row);
    table_->setItem(row, KeyColumn, new QTableWidgetItem(key));
    table_->setItem(row, ValueColumn, new QTableWidgetItem(value));
}

void TagDialog::keepPage()
{
    if (shown_ < 0 || shown_ >= pages_.size())
        return;
    TagList kept;
    for (int row = 0; row < table_->rowCount(); row++) {
        const QTableWidgetItem *k = table_->item(row, KeyColumn);
        const QTableWidgetItem *v = table_->item(row, ValueColumn);
        kept.append({k ? k->text() : QString(), v ? v->text() : QString()});
    }
    pages_[shown_].tags = kept;
}

void TagDialog::showPage(int page)
{
    if (page == shown_ || page < 0 || page >= pages_.size())
        return;
    keepPage();
    shown_ = page;
    table_->setRowCount(0);
    for (const auto &t : pages_[page].tags)
        addRow(t.first, t.second);
}

QVector<TagList> TagDialog::tags() const
{
    QVector<TagList> all;
    for (const Page &p : pages_) {
        TagList clean;
        for (const auto &t : p.tags) {
            QString key = t.first.trimmed().toUpper();
            QString value = t.second.trimmed();
            if (!key.isEmpty() && !value.isEmpty())
                clean.append({key, value});
        }
        all.append(clean);
    }
    return all;
}

QString TagDialog::check(int *page, int *row) const
{
    for (int p = 0; p < pages_.size(); p++) {
        const TagList &tags = pages_[p].tags;
        for (int r = 0; r < tags.size(); r++) {
            QString key = tags[r].first.trimmed().toUpper();
            QString value = tags[r].second.trimmed();
            *page = p;
            *row = r;
            if (key.isEmpty() && !value.isEmpty())
                return tr("A value with no tag: %1").arg(value);
            /* Vorbis comments' rule, which every format here takes. */
            for (QChar c : key)
                if (c.unicode() < 0x20 || c.unicode() > 0x7D ||
                    c == QLatin1Char('='))
                    return tr("A tag's name is ASCII, with no \"=\": %1")
                        .arg(key);
            madrip_error e;
            QByteArray k = key.toUtf8(), v = value.toUtf8();
            if (madrip_vocab_check(k.constData(), v.constData(), nullptr, 0,
                                   &e) != MADRIP_OK)
                return QStringLiteral("%1: %2").arg(
                    key, QString::fromUtf8(e.message));
        }
    }
    return QString();
}

void TagDialog::accept()
{
    keepPage();
    int page = 0, row = 0;
    QString why = check(&page, &row);
    if (why.isEmpty()) {
        QDialog::accept();
        return;
    }
    /* Where it is, and why. */
    pageBox_->setCurrentIndex(page);
    showPage(page);
    table_->setCurrentCell(row, ValueColumn);
    problem_->setText(why);
    problem_->show();
}
