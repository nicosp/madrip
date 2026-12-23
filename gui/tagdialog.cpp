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

#include <algorithm>

#include <madrip/vocab.h>

namespace {

enum { KeyColumn,
       ValueColumn };

/* The tags people know, in the order the dialog shows them, by the names
 * it shows; the keys, as Picard names them, are in the tool tips.  What is
 * not here comes after, then MusicBrainz's IDs. */
const struct {
    const char *key, *name;
} known[] = {
    {"TITLE", QT_TRANSLATE_NOOP("TagDialog", "Title")},
    {"ARTIST", QT_TRANSLATE_NOOP("TagDialog", "Artist")},
    {"ALBUM", QT_TRANSLATE_NOOP("TagDialog", "Album")},
    {"ALBUMARTIST", QT_TRANSLATE_NOOP("TagDialog", "Album artist")},
    {"DATE", QT_TRANSLATE_NOOP("TagDialog", "Date")},
    {"ORIGINALDATE", QT_TRANSLATE_NOOP("TagDialog", "Original date")},
    {"ORIGINALYEAR", QT_TRANSLATE_NOOP("TagDialog", "Original year")},
    {"GENRE", QT_TRANSLATE_NOOP("TagDialog", "Genre")},
    {"MOOD", QT_TRANSLATE_NOOP("TagDialog", "Mood")},
    {"TRACKNUMBER", QT_TRANSLATE_NOOP("TagDialog", "Track number")},
    {"TRACKTOTAL", QT_TRANSLATE_NOOP("TagDialog", "Tracks")},
    {"DISCNUMBER", QT_TRANSLATE_NOOP("TagDialog", "Disc number")},
    {"DISCTOTAL", QT_TRANSLATE_NOOP("TagDialog", "Discs")},
    {"DISCSUBTITLE", QT_TRANSLATE_NOOP("TagDialog", "Disc title")},
    {"COMPOSER", QT_TRANSLATE_NOOP("TagDialog", "Composer")},
    {"LYRICIST", QT_TRANSLATE_NOOP("TagDialog", "Lyricist")},
    {"WRITER", QT_TRANSLATE_NOOP("TagDialog", "Songwriter")},
    {"ARRANGER", QT_TRANSLATE_NOOP("TagDialog", "Arranger")},
    {"CONDUCTOR", QT_TRANSLATE_NOOP("TagDialog", "Conductor")},
    {"PERFORMER", QT_TRANSLATE_NOOP("TagDialog", "Performer")},
    {"PRODUCER", QT_TRANSLATE_NOOP("TagDialog", "Producer")},
    {"ENGINEER", QT_TRANSLATE_NOOP("TagDialog", "Engineer")},
    {"MIXER", QT_TRANSLATE_NOOP("TagDialog", "Mixer")},
    {"REMIXER", QT_TRANSLATE_NOOP("TagDialog", "Remixer")},
    {"LABEL", QT_TRANSLATE_NOOP("TagDialog", "Label")},
    {"CATALOGNUMBER", QT_TRANSLATE_NOOP("TagDialog", "Catalogue number")},
    {"BARCODE", QT_TRANSLATE_NOOP("TagDialog", "Barcode")},
    {"ISRC", QT_TRANSLATE_NOOP("TagDialog", "ISRC")},
    {"MEDIA", QT_TRANSLATE_NOOP("TagDialog", "Medium")},
    {"RELEASECOUNTRY", QT_TRANSLATE_NOOP("TagDialog", "Release country")},
    {"RELEASETYPE", QT_TRANSLATE_NOOP("TagDialog", "Release type")},
    {"RELEASESTATUS", QT_TRANSLATE_NOOP("TagDialog", "Release status")},
    {"COMPILATION", QT_TRANSLATE_NOOP("TagDialog", "Compilation")},
    {"GROUPING", QT_TRANSLATE_NOOP("TagDialog", "Grouping")},
    {"COMMENT", QT_TRANSLATE_NOOP("TagDialog", "Comment")},
    {"COPYRIGHT", QT_TRANSLATE_NOOP("TagDialog", "Copyright")},
    {"LANGUAGE", QT_TRANSLATE_NOOP("TagDialog", "Language")},
    {"SCRIPT", QT_TRANSLATE_NOOP("TagDialog", "Script")},
    {"BPM", QT_TRANSLATE_NOOP("TagDialog", "BPM")},
    {"ARTISTS", QT_TRANSLATE_NOOP("TagDialog", "Artists, each")},
    {"TITLESORT", QT_TRANSLATE_NOOP("TagDialog", "Title, for sorting")},
    {"ARTISTSORT", QT_TRANSLATE_NOOP("TagDialog", "Artist, for sorting")},
    {"ALBUMSORT", QT_TRANSLATE_NOOP("TagDialog", "Album, for sorting")},
    {"ALBUMARTISTSORT",
     QT_TRANSLATE_NOOP("TagDialog", "Album artist, for sorting")},
    {"COMPOSERSORT", QT_TRANSLATE_NOOP("TagDialog", "Composer, for sorting")},
    {"ASIN", QT_TRANSLATE_NOOP("TagDialog", "Amazon ID (ASIN)")},
    {"MUSICBRAINZ_ALBUMID",
     QT_TRANSLATE_NOOP("TagDialog", "MusicBrainz release")},
    {"MUSICBRAINZ_RELEASEGROUPID",
     QT_TRANSLATE_NOOP("TagDialog", "MusicBrainz release group")},
    {"MUSICBRAINZ_ALBUMARTISTID",
     QT_TRANSLATE_NOOP("TagDialog", "MusicBrainz album artist")},
    {"MUSICBRAINZ_ARTISTID",
     QT_TRANSLATE_NOOP("TagDialog", "MusicBrainz artist")},
    {"MUSICBRAINZ_TRACKID",
     QT_TRANSLATE_NOOP("TagDialog", "MusicBrainz recording")},
    {"MUSICBRAINZ_RELEASETRACKID",
     QT_TRANSLATE_NOOP("TagDialog", "MusicBrainz track")},
    {"MUSICBRAINZ_WORKID",
     QT_TRANSLATE_NOOP("TagDialog", "MusicBrainz work")},
    {"MUSICBRAINZ_DISCID",
     QT_TRANSLATE_NOOP("TagDialog", "MusicBrainz disc ID")},
};

/* The name @key is shown by: its own, if it has no other. */
QString nameOf(const QString &key)
{
    const QString k = key.trimmed().toUpper();
    for (const auto &t : known)
        if (k == QLatin1String(t.key))
            return TagDialog::tr(t.name);
    return key;
}

/* The key typed as @text: a name's, or itself. */
QString keyOf(const QString &text)
{
    const QString s = text.trimmed();
    for (const auto &t : known)
        if (s.compare(TagDialog::tr(t.name), Qt::CaseInsensitive) == 0)
            return QString::fromLatin1(t.key);
    return s;
}

/* Where @key comes in the list. */
int placeOf(const QString &key)
{
    const QString k = key.trimmed().toUpper();
    const int count = int(sizeof(known) / sizeof(known[0]));
    int ids = count; /* the first of the IDs: ASIN */
    for (int i = 0; i < count; i++) {
        if (qstrcmp(known[i].key, "ASIN") == 0)
            ids = i;
        if (k == QLatin1String(known[i].key))
            return i < ids ? i : count + 1 + i;
    }
    return k.startsWith(QLatin1String("MUSICBRAINZ_")) ? 3 * count : count;
}

/* Keys shown and typed by their names, completed from those above and the
 * pages' own; values, for a key with a vocabulary (GENRE,
 * RELEASECOUNTRY...), from it.  The table holds the keys. */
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

    void setEditorData(QWidget *editor, const QModelIndex &index) const override
    {
        QStyledItemDelegate::setEditorData(editor, index);
        if (index.column() == KeyColumn)
            static_cast<QLineEdit *>(editor)->setText(
                nameOf(index.data().toString()));
    }

    void setModelData(QWidget *editor, QAbstractItemModel *model,
                      const QModelIndex &index) const override
    {
        if (index.column() == KeyColumn)
            model->setData(index,
                           keyOf(static_cast<QLineEdit *>(editor)->text()));
        else
            QStyledItemDelegate::setModelData(editor, model, index);
    }

  protected:
    void initStyleOption(QStyleOptionViewItem *option,
                         const QModelIndex &index) const override
    {
        QStyledItemDelegate::initStyleOption(option, index);
        if (index.column() == KeyColumn)
            option->text = nameOf(index.data().toString());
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
    for (const auto &k : known) {
        seen.insert(QString::fromLatin1(k.key));
        keys << tr(k.name);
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
    /* The key itself, for who knows it by that. */
    connect(table_, &QTableWidget::itemChanged, this,
            [](QTableWidgetItem *item) {
                if (item->column() == KeyColumn &&
                    item->toolTip() != item->text())
                    item->setToolTip(item->text());
            });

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
    /* The values of one key stay in their order. */
    TagList &tags = pages_[page].tags;
    std::stable_sort(tags.begin(), tags.end(), [](const auto &a, const auto &b) {
        return placeOf(a.first) < placeOf(b.first);
    });
    for (const auto &t : tags)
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
